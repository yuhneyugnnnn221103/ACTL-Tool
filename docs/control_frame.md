# Bản tin điều khiển (RDPU Sim)

Không còn khung điều khiển tổng 107 byte có mask: mỗi lệnh điều khiển là một **bản tin độc lập**, gửi qua đường **Ethernet** tới ACTL (Gateway), có thêm phần đầu `DEV + LEN` sau `AB CD` (xem `proto/gateway_header_proto.h`): `[AB CD][DEV][LEN 2B big-endian][CMD ...][...][CRC][E1 E2]`, LEN = tổng độ dài cả khung sau khi chèn, CRC vẫn tính từ byte địa chỉ.

| Bản tin | CMD | Khung gốc | DEV | LEN (cả DEV + LEN) |
|---|---|---|---|---|
| Điều khiển TRB | `A2 A2` | 14 byte | `01` | 17 |
| Beam TRB | `14 14` | 17 byte | `01` | 20 |
| Điều khiển PSU | `01 01` | 13 byte | `02` | 16 |

- Mọi khung TRB và PSU tính CRC từ byte địa chỉ (ngay sau CMD); khung beam tính CRC từ header (mục dưới).
- Bản tin beam (RDPU) **không đi qua Ethernet**: gửi xuống cổng RS422 COM bản tin 47 byte = `AB CD 05 LEN(2B big-endian = 00 2F)` + khối 42 byte (LEN = tổng độ dài cả bản tin). Không có DEV.

## Phần điều khiển beam (42 byte)

Ba khung 14 byte nối nhau, ứng với ba mode (byte 10 của MODE lần lượt `01`, `10`, `11`); mỗi khung có ESP, BETA, FREQ và MODE (byte 9) **riêng**, nhập ở ba cột trên trang Giả lập beam RDPU, gửi qua RS422 COM sau phần đầu `AB CD 05 00 2F` (5 byte):

`AB CD | ESP(2) | BETA(2) | FREQ(2) | MODE(2) | CRC(2) | EF FF`, mọi trường 2 byte **little endian**.

**CRC16-CCITT-FALSE của khung beam tính từ header (`AB CD`) tới hết MODE (byte 1..10)**, ghi byte thấp trước. Chỉ riêng khung beam tính như vậy.
