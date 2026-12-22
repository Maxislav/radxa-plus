#include "rtsp_source.h"

#include <gst/app/gstappsink.h>

#include <cstdio>
#include <cstring>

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
    char desc[2048];
    snprintf(desc, sizeof(desc),
             "rtspsrc name=src location=\"%s\" latency=0 %s ! rtph264depay ! h264parse ! decodebin ! "
             "videoconvert ! videoscale ! video/x-raw,format=RGB,width=%d,height=%d ! "
             "appsink name=sink sync=false max-buffers=1 drop=true",
             url_.c_str(), tcp_ ? "protocols=tcp" : "", width_, height_);

    GError* err = nullptr;
    pipeline_ = gst_parse_launch(desc, &err);
    if (!pipeline_) {
        fprintf(stderr, "gst_parse_launch: %s\n", err ? err->message : "?");
        if (err) g_error_free(err);
        return false;
    }
    if (err) g_error_free(err);

    sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "sink");
    if (!user_.empty()) {
        // логин и пароль задаём свойствами элемента: не попадают в строку конвейера, URL и сообщения об ошибках
        GstElement* src = gst_bin_get_by_name(GST_BIN(pipeline_), "src");
        if (src) {
            g_object_set(src, "user-id", user_.c_str(), "user-pw", password_.c_str(), NULL);
            gst_object_unref(src);
        }
    }
    if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        fprintf(stderr, "не удалось запустить конвейер\n");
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

bool RtspSource::Read(image_buffer_t* img, int timeout_ms)
{
    if (!pipeline_) return false;

    GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink_), (GstClockTime)timeout_ms * GST_MSECOND);
    if (!sample) {
        // сообщение об ошибке шины, если оно есть
        GstBus* bus = gst_element_get_bus(pipeline_);
        GstMessage* msg = gst_bus_pop_filtered(bus, (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
        if (msg) {
            if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
                GError* e = nullptr;
                gst_message_parse_error(msg, &e, nullptr);
                fprintf(stderr, "GStreamer: %s\n", e ? e->message : "ошибка");
                if (e) g_error_free(e);
            } else {
                fprintf(stderr, "GStreamer: конец потока\n");
            }
            gst_message_unref(msg);
        }
        gst_object_unref(bus);
        return false;
    }

    GstBuffer* buf = gst_sample_get_buffer(sample);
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
            fprintf(stderr, "неожиданный размер кадра: %zu байт\n", (size_t)map.size);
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
