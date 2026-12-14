// Đường beam: Link + SerialTransport gửi đúng 47 byte (AB CD 05 LEN + 42 byte beam nguyên vẹn, không DEV) xuống cổng COM.
// Dùng cặp pty của Linux làm cổng COM giả, nên chỉ build trên Unix.
#include "../core/frame.h"
#include "../core/link.h"
#include "../core/serial_transport.h"
#include "../proto/beam_proto.h"
#include <QSignalSpy>
#include <QtTest>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>

class BeamSerialTest : public QObject {
    Q_OBJECT
private slots:
    void beamBlockIsSentRawOverSerial()
    {
        const int master = posix_openpt(O_RDWR | O_NOCTTY);
        QVERIFY(master >= 0);
        QVERIFY(grantpt(master) == 0 && unlockpt(master) == 0);
        const QString slave = QString::fromLatin1(ptsname(master));

        core::FrameRegistry registry;                       // đường beam không nhận bản tin nào
        auto *transport = new core::SerialTransport(slave, 115200);
        core::Link link(QStringLiteral("beam"), transport, &registry);
        link.start();
        QTRY_COMPARE_WITH_TIMEOUT(transport->state(), core::Transport::State::Connected, 2000);

        proto::beam::Params p;
        p.frame[0] = {12.3, -4.5, 2400, 5};
        p.frame[2] = {3276.7, -3276.8, 65535, 255};
        const QByteArray block = proto::beam::buildPacket(p);
        QCOMPARE(block.size(), 47);
        QCOMPARE(block.left(5), QByteArray::fromHex("ABCD05002F"));
        QCOMPARE(block.mid(5), proto::beam::buildFrame(p));
        core::Request r;
        r.data = block;
        link.send(r);

        QByteArray got;
        QElapsedTimer clock;
        clock.start();
        while (got.size() < 47 && clock.elapsed() < 2000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            pollfd pfd{master, POLLIN, 0};
            if (poll(&pfd, 1, 20) > 0) {
                char buf[256];
                const ssize_t n = read(master, buf, sizeof buf);
                if (n > 0) got.append(buf, int(n));
            }
        }
        QCOMPARE(got, block);                                // đúng 47 byte, không thêm byte nào
        link.stop();
        close(master);
    }
};

QTEST_MAIN(BeamSerialTest)
#include "beam_serial_test.moc"
