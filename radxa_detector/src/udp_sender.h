// Отправка рамок по UDP в формате приёмника msposd-plus (osd.c, accept_detections_packet).
//
// Датаграмма = N записей по 12 байт, без заголовка, все поля big-endian u16:
//   x, y, width, height, class_id, confidence
// x, y (левый и верхний край), width и height заданы в долях кадра 0..1000 (1000 = вся ширина или
// высота, DETECTION_SCALE в osd.c), confidence в промилле 0..1000. Приёмник отбросит всю датаграмму,
// если x, y, width или height больше 1000, width или height равны 0 либо confidence больше 1000.
// Размер датаграммы <= 8192 байт.
#ifndef UDP_SENDER_H_
#define UDP_SENDER_H_

#include <netinet/in.h>
#include <stdint.h>

#include <string>
#include <vector>

struct DetectionItem {
    uint16_t x, y;
    uint16_t width, height;
    uint16_t class_id;
    uint16_t confidence;  // 0..1000
};

class UdpSender {
public:
    ~UdpSender();
    bool Open(const std::string& ip, int port);
    // Отправляет рамки одной или несколькими датаграммами (не больше kMaxPerDatagram записей в каждой,
    // чтобы не фрагментироваться при MTU 1500). Пустой список ничего не отправляет.
    bool Send(const std::vector<DetectionItem>& items);

    static const size_t kRecordSize = 12;
    static const size_t kMaxPerDatagram = 100;  // 1200 байт

private:
    int fd_ = -1;
    sockaddr_in addr_{};
};

#endif
