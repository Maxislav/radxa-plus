// RTSP (H.264) -> YOLOv8 на NPU RK3566 -> UDP (рамки в формате msposd-plus: x, y, w, h, класс, уверенность).
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "config.h"
#include "image_utils.h"
#include "rtsp_source.h"
#include "udp_sender.h"
#include "yolov8.h"

static const int FRAME_W = 416;
static const int FRAME_H = 234;  // 16:9 (416x234)
// Система координат приёмника (msposd-plus osd.c: DETECTION_SOURCE_WIDTH/HEIGHT).
// Весь кадр 416x234 растягивается на 640x352.
static const int OSD_W = 640;
static const int OSD_H = 352;
static const int READ_TIMEOUT_MS = 5000;
static const int RECONNECT_DELAY_S = 2;

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Папка, где лежит исполняемый файл (config.yml, model/ и lib/ ищутся относительно неё).
static std::string ExeDir()
{
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = 0;
    std::string p(buf);
    size_t slash = p.rfind('/');
    return slash == std::string::npos ? "." : p.substr(0, slash);
}

int main(int argc, char** argv)
{
    if (argc > 1) {
        fprintf(stderr, "Флаги не используются. Все настройки в файле config.yml рядом с программой "
                        "(rtsp_url, udp_ip, udp_port, model, conf, tcp, verbose).\n");
        return 2;
    }

    // Работаем из папки программы: так находятся ./model/coco_80_labels_list.txt и путь к модели из config.yml,
    // независимо от того, откуда запущена программа (systemd, ssh и т.д.).
    const std::string dir = ExeDir();
    if (chdir(dir.c_str()) != 0) perror("chdir");

    Config cfg;
    std::string err;
    if (!LoadConfig("config.yml", &cfg, &err)) {
        fprintf(stderr, "ошибка настроек: %s\n(файл: %s/config.yml)\n", err.c_str(), dir.c_str());
        return 2;
    }
    if (!LoadCredentials(".env", &cfg, &err)) {
        fprintf(stderr, "ошибка авторизации: %s\n", err.c_str());
        return 2;
    }
    const std::string& rtsp = cfg.rtsp_url;
    const std::string& model = cfg.model;
    const float conf = cfg.conf;
    const bool tcp = cfg.tcp, verbose = cfg.verbose;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    printf("настройки: rtsp=%s udp=%s:%d model=%s conf=%.2f tcp=%d\n", rtsp.c_str(), cfg.udp_ip.c_str(),
           cfg.udp_port, model.c_str(), conf, (int)tcp);
    if (cfg.rtsp_user.empty()) printf("авторизация RTSP: не задана\n");
    else printf("авторизация RTSP: пользователь %s, пароль задан\n", cfg.rtsp_user.c_str());

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    UdpSender sender;
    if (!sender.Open(cfg.udp_ip, cfg.udp_port)) return 1;

    rknn_app_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    init_post_process();  // читает ./model/coco_80_labels_list.txt относительно текущей папки
    if (init_yolov8_model(model.c_str(), &ctx) != 0) {
        fprintf(stderr, "не удалось загрузить модель %s\n", model.c_str());
        return 1;
    }

    RtspSource source(rtsp, FRAME_W, FRAME_H, tcp, cfg.rtsp_user, cfg.rtsp_password);
    uint32_t frame_id = 0;
    bool opened = false;

    while (!g_stop) {
        if (!opened) {
            if (!source.Open()) {
                sleep(RECONNECT_DELAY_S);
                continue;
            }
            opened = true;
            printf("подключено к %s\n", rtsp.c_str());
        }

        image_buffer_t img;
        if (!source.Read(&img, READ_TIMEOUT_MS)) {
            if (g_stop) break;
            fprintf(stderr, "нет кадров, переподключение через %d с\n", RECONNECT_DELAY_S);
            source.Close();
            opened = false;
            sleep(RECONNECT_DELAY_S);
            continue;
        }

        object_detect_result_list res;
        if (inference_yolov8_model(&ctx, &img, &res) != 0) {
            fprintf(stderr, "ошибка инференса\n");
            continue;
        }

        std::vector<DetectionItem> items;
        for (int i = 0; i < res.count; i++) {
            const object_detect_result& d = res.results[i];
            if (d.prop < conf) continue;

            // рамка в координатах кадра 416x234 -> координаты приёмника 640x352
            int l = clampi(d.box.left, 0, FRAME_W), r = clampi(d.box.right, 0, FRAME_W);
            int t = clampi(d.box.top, 0, FRAME_H), b = clampi(d.box.bottom, 0, FRAME_H);
            int x = l * OSD_W / FRAME_W, y = t * OSD_H / FRAME_H;
            int w = r * OSD_W / FRAME_W - x, h = b * OSD_H / FRAME_H - y;
            if (w <= 0 || h <= 0) continue;  // приёмник отбрасывает всю датаграмму с нулевым размером

            DetectionItem it;
            it.x = (uint16_t)x;
            it.y = (uint16_t)y;
            it.width = (uint16_t)w;
            it.height = (uint16_t)h;
            it.class_id = (uint16_t)d.cls_id;
            it.confidence = (uint16_t)clampi((int)(d.prop * 1000.0f + 0.5f), 0, 1000);  // промилле
            items.push_back(it);
            if (verbose)
                printf("#%u %s %.2f x=%d y=%d %dx%d\n", frame_id, coco_cls_to_name(d.cls_id), d.prop, x, y, w, h);
        }
        if (!items.empty() && !sender.Send(items)) perror("sendto");
        frame_id++;
    }

    source.Close();
    release_yolov8_model(&ctx);
    deinit_post_process();
    return 0;
}
