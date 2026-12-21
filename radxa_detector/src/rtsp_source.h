// Приём H.264-видео по RTSP через GStreamer, выдаёт кадры RGB888 заданного размера.
#ifndef RTSP_SOURCE_H_
#define RTSP_SOURCE_H_

#include <string>
#include <vector>

#include <gst/gst.h>

#include "common.h"

class RtspSource {
public:
    // user/password необязательны; передаются в rtspsrc как свойства (не в URL), поэтому спецсимволы в пароле безопасны.
    RtspSource(const std::string& url, int width, int height, bool tcp,
               const std::string& user = "", const std::string& password = "");
    ~RtspSource();

    // Запускает конвейер. false при ошибке построения.
    bool Open();
    void Close();

    // Блокируется до кадра (timeout_ms). Заполняет img, указывающий на внутренний буфер,
    // действителен до следующего вызова. false: таймаут, обрыв или EOS (нужен Close()+Open()).
    bool Read(image_buffer_t* img, int timeout_ms);

private:
    std::string url_;
    int width_, height_;
    bool tcp_;
    std::string user_, password_;
    GstElement* pipeline_ = nullptr;
    GstElement* sink_ = nullptr;
    std::vector<unsigned char> frame_;
};

#endif
