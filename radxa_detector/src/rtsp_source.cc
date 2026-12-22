#include "rtsp_source.h"

#include <gst/app/gstappsink.h>

#include <cstdio>
#include <time.h>

#include <cstring>

#include "log.h"

RtspSource::RtspSource(const std::string& url, int width, int height, bool tcp, const std::string& user,
                       const std::string& password)
    : url_(url), width_(width), height_(height), tcp_(tcp), user_(user), password_(password)
{
    gst_init(nullptr, nullptr);
}

RtspSource::~RtspSource() { Close(); }

bool RtspSource::Open()
{
    // decodebin выберет mppvideodec (VPU RK3566), если установлен gstreamer-rockchip, иначе avdec_h264.
    // videoscale приводит кадр к width x height (для 16:9 источника получится 480x270).
    // Свежесть картинки: после декодера стоит очередь на ОДИН кадр с сбросом старых (leaky=downstream). Она разрывает поток
    // на две нити: декодер всегда работает на полной скорости и не копит пакеты в сокете и jitterbuffer, а медленная
    // конвертация RGB и масштабирование берут только самый новый декодированный кадр. appsink (max-buffers=1, drop=true)
    // тоже оставляет только новейший кадр, пока мы заняты инференсом. drop-on-latency: jitterbuffer не растёт.
    // Сначала масштабирование (в NV12 это вдвое меньше данных), потом конвертация в RGB уже маленького кадра, обе операции в 4 потока:
    // на плате программная конвертация 640x360 в RGB с масштабированием занимала ~49 мс на кадр и ограничивала поток 20 к/с.
    char desc[2048];
    snprintf(desc, sizeof(desc),
             "rtspsrc name=src location=\"%s\" latency=0 drop-on-latency=true %s ! rtph264depay ! h264parse name=parse ! decodebin ! "
             "queue name=freshq max-size-buffers=1 max-size-bytes=0 max-size-time=0 leaky=downstream ! "
             "videoscale n-threads=4 ! video/x-raw,width=%d,height=%d ! videoconvert n-threads=4 ! video/x-raw,format=RGB ! "
             "appsink name=sink sync=false max-buffers=1 drop=true",
             url_.c_str(), tcp_ ? "protocols=tcp" : "", width_, height_);

    GError* err = nullptr;
    pipeline_ = gst_parse_launch(desc, &err);
    if (!pipeline_) {
        LOGE("gst_parse_launch: %s", err ? err->message : "?");
        if (err) g_error_free(err);
        return false;
    }
    if (err) g_error_free(err);

    sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "sink");
    arrived_ = 0;
    pulled_ = 0;
    last_arrival_ns_ = 0;
    last_dec_ms_ = -1;
    {
        std::lock_guard<std::mutex> lk(parsed_mu_);
        parsed_.clear();
    }
    {
        // проба на выходе h264parse: момент, когда разобранный кадр H.264 передан декодеру
        GstElement* parse = gst_bin_get_by_name(GST_BIN(pipeline_), "parse");
        if (parse) {
            GstPad* pad = gst_element_get_static_pad(parse, "src");
            if (pad) {
                gst_pad_add_probe(
                    pad, GST_PAD_PROBE_TYPE_BUFFER,
                    [](GstPad*, GstPadProbeInfo* info, gpointer self) -> GstPadProbeReturn {
                        static_cast<RtspSource*>(self)->NoteParsed(GST_PAD_PROBE_INFO_BUFFER(info));
                        return GST_PAD_PROBE_OK;
                    },
                    this, nullptr);
                gst_object_unref(pad);
            }
            gst_object_unref(parse);
        }
    }
    if (sink_) {
        // проба на входе appsink: время и число пришедших кадров (чтобы видеть возраст и отброшенные)
        GstPad* sinkpad = gst_element_get_static_pad(sink_, "sink");
        if (sinkpad) {
            gst_pad_add_probe(
                sinkpad, GST_PAD_PROBE_TYPE_BUFFER,
                [](GstPad*, GstPadProbeInfo* info, gpointer self) -> GstPadProbeReturn {
                    static_cast<RtspSource*>(self)->NoteArrival(GST_PAD_PROBE_INFO_BUFFER(info));
                    return GST_PAD_PROBE_OK;
                },
                this, nullptr);
            gst_object_unref(sinkpad);
        }
    }
    if (!user_.empty()) {
        // логин и пароль задаём свойствами элемента: не попадают в строку конвейера, URL и сообщения об ошибках
        GstElement* src = gst_bin_get_by_name(GST_BIN(pipeline_), "src");
        if (src) {
            g_object_set(src, "user-id", user_.c_str(), "user-pw", password_.c_str(), NULL);
            gst_object_unref(src);
        }
    }
    if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        LOGE("не удалось запустить конвейер GStreamer");
        Close();
        return false;
    }
    return true;
}

void RtspSource::Close()
{
    if (pipeline_) {
        gst_element_set_state(pipeline_, GST_STATE_NULL);
        if (sink_) gst_object_unref(sink_);
        gst_object_unref(pipeline_);
        pipeline_ = nullptr;
        sink_ = nullptr;
    }
}

static long long MonoNs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void RtspSource::NoteParsed(GstBuffer* buf)
{
    if (!buf || !GST_BUFFER_PTS_IS_VALID(buf)) return;
    std::lock_guard<std::mutex> lk(parsed_mu_);
    parsed_.push_back(std::make_pair((long long)GST_BUFFER_PTS(buf), MonoNs()));
    while (parsed_.size() > 128) parsed_.pop_front();
}

void RtspSource::NoteArrival(GstBuffer* buf)
{
    const long long now = MonoNs();
    last_arrival_ns_ = now;
    arrived_++;
    double dec = -1;
    if (buf && GST_BUFFER_PTS_IS_VALID(buf)) {
        const long long pts = (long long)GST_BUFFER_PTS(buf);
        std::lock_guard<std::mutex> lk(parsed_mu_);
        for (size_t i = 0; i < parsed_.size(); i++) {
            if (parsed_[i].first == pts) {
                dec = (now - parsed_[i].second) / 1e6;
                parsed_.erase(parsed_.begin(), parsed_.begin() + i + 1);  // более ранние кадры уже отброшены или обработаны
                break;
            }
        }
    }
    last_dec_ms_ = dec;
}

bool RtspSource::Read(image_buffer_t* img, int timeout_ms)
{
    if (!pipeline_) return false;

    GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink_), (GstClockTime)timeout_ms * GST_MSECOND);

    // сообщения шины: предупреждения пишем всегда, ошибку и конец потока (причина обрыва) тоже
    GstBus* bus = gst_element_get_bus(pipeline_);
    GstMessage* msg;
    while ((msg = gst_bus_pop_filtered(bus, (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_WARNING | GST_MESSAGE_EOS))) !=
           nullptr) {
        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR || GST_MESSAGE_TYPE(msg) == GST_MESSAGE_WARNING) {
            const bool is_err = GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR;
            GError* e = nullptr;
            gchar* dbg = nullptr;
            if (is_err) gst_message_parse_error(msg, &e, &dbg);
            else gst_message_parse_warning(msg, &e, &dbg);
            const char* src = GST_OBJECT_NAME(msg->src);
            Logf(is_err ? LOG_ERROR : LOG_WARN, "GStreamer %s от %s: %s%s%s", is_err ? "ошибка" : "предупреждение",
                 src ? src : "?", e ? e->message : "?", dbg ? " | " : "", dbg ? dbg : "");
            if (e) g_error_free(e);
            g_free(dbg);
        } else {
            LOGW("GStreamer: конец потока (EOS)");
        }
        gst_message_unref(msg);
    }
    gst_object_unref(bus);

    if (!sample) return false;

    {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        const long long now_ns = (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
        const long long arr = last_arrival_ns_.load();
        last_age_ms_ = arr > 0 ? (now_ns - arr) / 1e6 : 0.0;
        pulled_++;
    }
    GstBuffer* buf = gst_sample_get_buffer(sample);
    last_pts_ns_ = (buf && GST_BUFFER_PTS_IS_VALID(buf)) ? (long long)GST_BUFFER_PTS(buf) : -1;
    GstMapInfo map;
    bool ok = false;
    if (buf && gst_buffer_map(buf, &map, GST_MAP_READ)) {
        const size_t row = (size_t)width_ * 3;
        const size_t stride = map.size / height_;  // учитывает возможное выравнивание строк
        if (stride >= row && map.size >= stride * height_) {
            frame_.resize(row * height_);
            for (int y = 0; y < height_; y++) memcpy(&frame_[y * row], map.data + y * stride, row);
            ok = true;
        } else {
            LOGE("неожиданный размер кадра: %zu байт (ожидалось %dx%d RGB)", (size_t)map.size, width_, height_);
        }
        gst_buffer_unmap(buf, &map);
    }
    gst_sample_unref(sample);
    if (!ok) return false;

    memset(img, 0, sizeof(*img));
    img->width = width_;
    img->height = height_;
    img->width_stride = width_;
    img->height_stride = height_;
    img->format = IMAGE_FORMAT_RGB888;
    img->virt_addr = frame_.data();
    img->size = (int)frame_.size();
    img->fd = -1;
    return true;
}

// Диагностика после первого кадра: какой декодер выбран и какое разрешение у входящего потока.
void RtspSource::LogInfo()
{
    if (!pipeline_) return;

    GstElement* parse = gst_bin_get_by_name(GST_BIN(pipeline_), "parse");
    if (parse) {
        GstPad* pad = gst_element_get_static_pad(parse, "src");
        if (pad) {
            GstCaps* caps = gst_pad_get_current_caps(pad);
            if (caps) {
                gchar* str = gst_caps_to_string(caps);
                LOGI("поток с камеры (после h264parse): %s", str ? str : "?");
                g_free(str);
                gst_caps_unref(caps);
            } else {
                LOGW("поток с камеры: параметры (caps) ещё не определены");
            }
            gst_object_unref(pad);
        }
        gst_object_unref(parse);
    }

    // имена всех элементов конвейера: видно, какой декодер выбрал decodebin (mppvideodec = VPU, avdec_h264 = CPU)
    GstIterator* it = gst_bin_iterate_recurse(GST_BIN(pipeline_));
    GValue item = G_VALUE_INIT;
    std::string names;
    bool done = false;
    while (!done) {
        switch (gst_iterator_next(it, &item)) {
            case GST_ITERATOR_OK: {
                GstElement* el = GST_ELEMENT(g_value_get_object(&item));
                GstElementFactory* f = gst_element_get_factory(el);
                if (f && !GST_IS_BIN(el)) {
                    if (!names.empty()) names += ", ";
                    names += GST_OBJECT_NAME(GST_OBJECT(f));
                }
                g_value_reset(&item);
                break;
            }
            case GST_ITERATOR_RESYNC:
                gst_iterator_resync(it);
                names.clear();
                break;
            default:
                done = true;
                break;
        }
    }
    g_value_unset(&item);
    gst_iterator_free(it);
    LOGI("элементы конвейера: %s", names.c_str());
}
