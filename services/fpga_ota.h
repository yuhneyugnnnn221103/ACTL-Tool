#pragma once
#include "../core/link.h"
#include "../proto/fpga_ota_proto.h"
#include "../proto/gateway_header_proto.h"
#include <QPair>

namespace services {

// Nạp bitstream cho FPGA trên TRB. Bốn bước do người dùng bấm lần lượt:
//   1. checkOnline()   hỏi trạng thái từng TRB
//   2. erase()         xóa flash rồi chờ
//   3. load()          gửi liên tục mọi gói (không hỏi giữa chừng), sau gói cuối mới hỏi 0x88 từng TRB;
//                      nếu không lỗi thì ghi version mới (0x44) rồi đọc lại
//   4. bootAndVerify() yêu cầu boot rồi hỏi lại từng TRB
class FpgaOta : public QObject {
    Q_OBJECT
public:
    using Device = QPair<int, int>;

    struct Node {
        Device dev;
        bool online = false, failed = false;
        proto::fpgaota::Status status;
        QString note;
    };
    struct Options {
        bool broadcast = true;        // true: gửi FF/FF tới MỌI TRB; false: gửi riêng cho từng TRB trong danh sách
        int eraseWaitSec = 420;
        int packetGapMs = 5;          // nghỉ sau mỗi gói để FPGA kịp ghi flash
        int bootWaitMs = 10000;       // sau lệnh boot chờ chừng này (FPGA nạp lại bitstream) rồi mới hỏi 88
        QByteArray version;           // 4 byte ghi xuống TRB sau khi nạp xong không lỗi; 0 hoặc rỗng = không ghi
    };

    static bool registerFrames(core::FrameRegistry &registry);
    explicit FpgaOta(core::Link *link, QObject *parent = nullptr) : FpgaOta(link, proto::gwhdr::Trb, parent) {}
    // dev = thiết bị đích ghi vào byte DEV: Trb (mặc định) hoặc Actl (nạp code cho ACTL: chỉ một thiết bị, địa chỉ 00 00, không broadcast).
    FpgaOta(core::Link *link, proto::gwhdr::Device dev, QObject *parent = nullptr);

    bool busy() const { return m_phase != Phase::Idle; }
    const QList<Node> &nodes() const { return m_nodes; }
    void setNodes(const QList<Device> &devices);

    void checkOnline();
    void erase(const Options &options);
    void load(const QByteArray &firmware, const Options &options);
    bool erased() const { return m_erased; } // đã xóa và chờ xong, chưa nạp
    void skipEraseWait();
    void bootAndVerify(const Options &options);
    void cancel();

signals:
    void nodeChanged(int index);
    void phaseChanged(const QString &text);
    void progress(int done, int total);
    void finished(const QString &summary);

private:
    enum class Phase { Idle, Online, EraseWait, Load, PostCheck, WriteVersion, BootWait, Verify };
    static constexpr int kMaxTries = 3;

    bool usable(const Node &n) const { return n.online && !n.failed; }
    bool nextNode(bool onlyUsable);
    void query();
    void send(const QByteArray &frame, int gapMs, bool wait);
    void failNode(const QString &note);
    bool writeVersions();
    void loadPacket();
    void finish(const QString &summary);
    void onRequestFinished(quint64 id, bool ok, const core::Frame &reply);
    int countUsable() const;

    core::Link *m_link;
    proto::gwhdr::Device m_dev;
    QString m_noun;   // "TRB" hoặc "ACTL" trong thông báo
    QList<Node> m_nodes;
    Options m_opt;
    QByteArray m_firmware;
    Phase m_phase = Phase::Idle;
    quint64 m_waitId = 0;
    int m_node = -1, m_packet = 0, m_totalPackets = 0, m_countdown = 0;
    bool m_cancel = false, m_erased = false;
    QTimer m_timer;
};

} // namespace services
