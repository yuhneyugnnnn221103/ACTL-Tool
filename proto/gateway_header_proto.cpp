#include "gateway_header_proto.h"
#include "../core/frame.h"

namespace proto::gwhdr {

QByteArray insert(Device dev, const QByteArray &frame)
{
    if (frame.size() < kOffDevice || frame.size() + kExtra > 0xFFFF) return {};
    QByteArray f = frame;
    const int total = frame.size() + kExtra;
    QByteArray h;
    h.append(char(dev));
    h.append(char(total >> 8));
    h.append(char(total & 0xFF));
    f.insert(kOffDevice, h);
    return f;
}

QByteArray add(Device dev, const QByteArray &frame) { return insert(dev, frame); }

QByteArray strip(const QByteArray &frame)
{
    if (frame.size() < kOffDevice + kExtra) return {};
    const quint8 dev = quint8(frame.at(kOffDevice));
    if (dev < Trb || dev > Trsu) return {};
    if ((quint8(frame.at(kOffDevice + 1)) << 8 | quint8(frame.at(kOffDevice + 2))) != frame.size()) return {};
    QByteArray f = frame;
    f.remove(kOffDevice, kExtra);
    return f;
}

} // namespace proto::gwhdr
