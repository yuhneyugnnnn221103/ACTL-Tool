#pragma once
// Bảng mô tả trường của một bản tin: dùng chung cho giải mã, đóng gói (mô phỏng),
// màn chi tiết, tiêu đề CSV và so sánh ngưỡng. Thêm trường = thêm một dòng add().
#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace proto {

struct Field {
    QString name;
    int offset = 0;
    int size = 1;          // 1..4 byte, big-endian; không dấu trừ khi isSigned
    double scale = 1.0;    // giá trị = raw * scale + bias
    QString unit;
    QString group;         // nhóm hiển thị (dùng cho bản tin cấu hình)
    bool hex = false;      // hiển thị/nhập dạng hex (thanh ghi)
    QString note;          // mô tả chức năng, hiện làm tooltip
    bool isSigned = false; // số có dấu (bù 2 theo độ rộng trường)
    double bias = 0.0;     // cộng thêm sau khi nhân hệ số (ví dụ SHT31: -45 + 175 * raw / 65535)
};

// Chuỗi hiển thị một giá trị của trường: trường có hệ số quy đổi (có đơn vị) hiện số thập phân theo đơn vị, trường thô hiện số nguyên/số gốc.
inline QString formatValue(const Field &f, double v)
{
    if (f.unit.isEmpty() && f.scale == 1.0 && f.bias == 0.0) return QString::number(v, 'g', 10);
    const int decimals = f.unit == QLatin1String("V") ? 3 : f.unit == QLatin1String("mA") || f.unit == QLatin1String("%") ? 1 : 2;   // V, mA, %, °C / µs
    return QString::number(v, 'f', decimals);
}

// Đọc giá trị người dùng gõ cho một trường: "0x..." là hexa (dùng cho các thanh ghi), còn lại là số nguyên thập phân
// (số 0 đứng đầu vẫn là thập phân, không phải bát phân). Trường có dấu nhận thêm số âm; hexa của trường có dấu là mã bù hai
// theo độ rộng trường. Sai cú pháp hoặc vượt độ rộng trường thì trả false.
inline bool parseFieldInput(const Field &f, const QString &text, double &out)
{
    QString t = text.trimmed();
    const bool neg = t.startsWith(QLatin1Char('-'));
    if (neg) t.remove(0, 1);
    const bool isHex = t.startsWith(QLatin1String("0x"), Qt::CaseInsensitive);
    if (isHex) t.remove(0, 2);
    if (t.isEmpty() || (neg && !f.isSigned)) return false;
    bool ok = false;
    const qulonglong v = t.toULongLong(&ok, isHex ? 16 : 10);
    if (!ok || (neg && isHex)) return false;
    const int bits = 8 * f.size;
    const qulonglong max = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    if (f.isSigned) {
        const qulonglong half = 1ull << (bits - 1);
        if (isHex) {
            if (v > max) return false;
            out = v >= half ? double(qlonglong(v) - qlonglong(max) - 1) : double(v);
        } else if (neg ? v > half : v >= half) {
            return false;
        } else {
            out = neg ? -double(v) : double(v);
        }
        return true;
    }
    if (v > max) return false;
    out = double(v);
    return true;
}

class FieldTable {
public:
    int add(const QString &name, int offset, int size, double scale = 1.0, const QString &unit = {},
            const QString &group = {});
    int indexOf(const QString &group, const QString &name) const;
    void setHex(int index) { m_fields[index].hex = true; }
    void setNote(int index, const QString &note) { m_fields[index].note = note; }
    void setSigned(int index) { m_fields[index].isSigned = true; }
    void setBias(int index, double bias) { m_fields[index].bias = bias; }
    const QList<Field> &fields() const { return m_fields; }
    int size() const { return m_fields.size(); }

    QList<double> decode(const QByteArray &frame) const;
    void encode(const QList<double> &values, QByteArray &frame) const;

    // JSON nhóm theo group: { "Nhóm": { "TÊN": giá trị, ... }, ... }. fromJson giữ nguyên trường thiếu hoặc ngoài dải.
    QJsonObject toJson(const QList<double> &values) const;
    void fromJson(const QJsonObject &json, QList<double> &values) const;

private:
    QList<Field> m_fields;
};

} // namespace proto
