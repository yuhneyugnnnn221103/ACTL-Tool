#include "mode_proto.h"
#include "../core/frame.h"

namespace proto::mode {

QByteArray cmd() { return QByteArray::fromHex("0101"); }

QByteArray buildFrame(Mode m)
{
    QByteArray f(kLength, 0);
    f[0] = char(core::kHeader1);
    f[1] = char(core::kHeader2);
    f[kOffType] = char(kType);
    f[kOffLen] = char(kLength >> 8);
    f[kOffLen + 1] = char(kLength & 0xFF);
    f.replace(kOffCmd, 2, cmd());
    f[kOffMode] = char(m);                 // byte 8 (đếm từ 1); byte 9 = dự phòng 0x00
    core::seal(f, kCrcStart);
    return f;
}

QString name(Mode m) { return m == Debug ? QStringLiteral("Debug") : QStringLiteral("Normal"); }

} // namespace proto::mode
