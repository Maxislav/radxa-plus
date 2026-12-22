// Приём H.264-видео по RTSP через GStreamer, выдаёт кадры RGB888 заданного размера.
#ifndef RTSP_SOURCE_H_
#define RTSP_SOURCE_H_

#include <atomic>
#include <deque>
#include <mutex>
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

    // Пишет в журнал разрешение входящего потока и выбранный декодер (вызывать после первого кадра).
    void LogInfo();

    // PTS последнего кадра (нс от начала потока), -1 если неизвестен.
    long long LastPtsNs() const { return last_pts_ns_; }

    // Свежесть кадра. Возраст: сколько миллисекунд кадр пролежал в приёмнике (appsink), пока мы занимались предыдущим.
    // Чем меньше, тем свежее; по построению кадр всегда самый новый из пришедших.
    double LastAgeMs() const { return last_age_ms_; }
    // Сколько кадров пришло в приёмник за подключение и сколько из них мы взяли: разница = отброшено как устаревшие.
    unsigned long long ArrivedFrames() const { return arrived_.load(); }
    unsigned long long PulledFrames() const { return pulled_; }
    // Вызывается из потока GStreamer (проба на входе appsink).
    void NoteArrival(GstBuffer* buf);
    // Время обработки кадра в приёмнике: от выхода разобранного кадра H.264 (после h264parse) до готового RGB-кадра
    // на входе appsink (аппаратное декодирование + масштабирование + конвертация), мс. -1: не удалось сопоставить.
    void NoteParsed(GstBuffer* buf);
    double LastDecodeMs() const { return last_dec_ms_; }

private:
    std::string url_;
    int width_, height_;
    bool tcp_;
    std::string user_, password_;
    GstElement* pipeline_ = nullptr;
    GstElement* sink_ = nullptr;
    std::vector<unsigned char> frame_;
    long long last_pts_ns_ = -1;
    std::atomic<long long> last_arrival_ns_{0};
    std::atomic<unsigned long long> arrived_{0};
    unsigned long long pulled_ = 0;
    double last_age_ms_ = 0;
    std::atomic<double> last_dec_ms_{-1};
    std::mutex parsed_mu_;
    std::deque<std::pair<long long, long long>> parsed_;  // (PTS, время выхода из h264parse, нс)
};

#endif
