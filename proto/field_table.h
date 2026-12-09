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
