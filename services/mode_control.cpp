#include "mode_control.h"

namespace services {

ModeControl::ModeControl(core::Link *link, QObject *parent) : QObject(parent), m_link(link)
{
    connect(link, &core::Link::requestFinished, this, [this](quint64 id, bool ok, const core::Frame &) {
        const auto it = m_pending.constFind(id);
        if (it == m_pending.cend()) return;
        if (ok) { m_last = it.value(); m_hasSent = true; }
        emit modeSent(int(it.value()), ok);
        m_pending.erase(it);
    });
}

void ModeControl::sendMode(proto::mode::Mode mode)
{
    core::Request r;
    r.data = proto::mode::buildFrame(mode);   // không qua gwhdr::add: TYPE 0x06 thay cho byte thiết bị
    r.priority = 10;
    m_pending.insert(m_link->send(r), mode);
}

} // namespace services
