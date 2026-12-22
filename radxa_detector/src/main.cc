// RTSP (H.264) -> YOLOv8 на NPU RK3566 -> UDP (рамки в формате msposd-plus: x, y, w, h, класс, уверенность).
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include "config.h"
#include "image_drawing.h"
#include "image_utils.h"
#include "log.h"
#include "rtsp_source.h"
#include "time_sync.h"
#include "udp_sender.h"
#include "yolov8.h"

static const int FRAME_W = 480;
static const int FRAME_H = 270;  // 16:9 (480x270)
// Приёмник (msposd-plus osd.c, DETECTION_SCALE) ждёт x, y, width и height в долях кадра 0..1000:
// 1000 = вся ширина или высота видео. Разрешение детектора значения не имеет.
static const int SCALE = 1000;
static const int READ_TIMEOUT_MS = 5000;

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

static double NowMs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Рамка модели (пиксели кадра w_img x h_img) -> запись для приёмника в долях кадра 0..1000.
// false: рамка пустая или ниже порога.
static bool MakeItem(const object_detect_result& d, float conf, int w_img, int h_img, DetectionItem* it)
{
    if (d.prop < conf) return false;
    int l = clampi(d.box.left, 0, w_img), r = clampi(d.box.right, 0, w_img);
    int t = clampi(d.box.top, 0, h_img), b = clampi(d.box.bottom, 0, h_img);
    if (r <= l || b <= t) return false;  // пустая рамка
    // x и y строго меньше 1000: при 1000 приёмник рамку не рисует
    int x = clampi((l * SCALE + w_img / 2) / w_img, 0, SCALE - 1);
    int y = clampi((t * SCALE + h_img / 2) / h_img, 0, SCALE - 1);
    int w = (r * SCALE + w_img / 2) / w_img - x;
    int h = (b * SCALE + h_img / 2) / h_img - y;
    // width и height в диапазоне 1..1000 (0 или больше 1000: приёмник отбросит всю датаграмму);
    // правый и нижний край не выходят за кадр
    w = clampi(w, 1, SCALE - x);
    h = clampi(h, 1, SCALE - y);
    it->x = (uint16_t)x;
    it->y = (uint16_t)y;
    it->width = (uint16_t)w;
    it->height = (uint16_t)h;
    it->class_id = (uint16_t)d.cls_id;
    it->confidence = (uint16_t)clampi((int)(d.prop * 1000.0f + 0.5f), 0, 1000);  // промилле
    return true;
}

static double Percentile(std::vector<double> v, double p)
{
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t i = (size_t)(p * (v.size() - 1) + 0.5);
    return v[i];
}

// Проверка координат без камеры: обрабатывает картинку (test_image в config.yml), печатает рамки в пикселях картинки,
// в долях 0..1000 и в пикселях основного потока 1280x720 так, как их посчитает msposd, и рисует результат в logs/test_result.png.
// Заодно измеряет скорость инференса на NPU (30 прогонов).
static int RunTestImage(rknn_app_context_t* ctx, const Config& cfg, float conf)
{
    image_buffer_t img;
    memset(&img, 0, sizeof(img));
    if (read_image(cfg.test_image.c_str(), &img) != 0) {
        LOGE("test_image: не удалось прочитать %s", cfg.test_image.c_str());
        return 1;
    }
    LOGI("test_image: %s, %dx%d (ожидается %dx%d)", cfg.test_image.c_str(), img.width, img.height, FRAME_W, FRAME_H);
    if (img.width != FRAME_W || img.height != FRAME_H)
        LOGW("test_image: размер отличается от кадра детектора %dx%d, рамки в долях всё равно считаются от размера картинки", FRAME_W, FRAME_H);

    object_detect_result_list res;
    std::vector<double> times;
    for (int i = 0; i < 31; i++) {  // первый прогон прогревочный
        const double t0 = NowMs();
        if (inference_yolov8_model(ctx, &img, &res) != 0) {
            LOGE("test_image: ошибка инференса");
            return 1;
        }
        if (i > 0) times.push_back(NowMs() - t0);
    }
    LOGI("test_image: инференс на картинке (30 прогонов): среднее %.1f мс, p50 %.1f, p95 %.1f, мин %.1f, макс %.1f",
         [&] { double s = 0; for (double t : times) s += t; return s / times.size(); }(), Percentile(times, 0.5),
         Percentile(times, 0.95), Percentile(times, 0.0), Percentile(times, 1.0));

    const int VW = 1280, VH = 720;  // основной поток, на котором msposd рисует рамки
    LOGI("test_image: найдено объектов %d (порог conf=%.2f)", res.count, conf);
    for (int i = 0; i < res.count; i++) {
        const object_detect_result& d = res.results[i];
        DetectionItem it;
        const bool ok = MakeItem(d, conf, img.width, img.height, &it);
        // как считает msposd (osd.c, draw_detection_i4): left = x*W/1000, right = ((x+w)*W - 1)/1000
        const int l = it.x * VW / SCALE, t = it.y * VH / SCALE;
        const int r = ((it.x + it.width) * VW - 1) / SCALE, b = ((it.y + it.height) * VH - 1) / SCALE;
        LOGI("  %-12s %.2f  пиксели картинки L%d T%d R%d B%d | доли 0..1000 x=%d y=%d w=%d h=%d | на %dx%d: L%d T%d R%d B%d%s",
             coco_cls_to_name(d.cls_id), d.prop, d.box.left, d.box.top, d.box.right, d.box.bottom, it.x, it.y, it.width,
             it.height, VW, VH, l, t, r, b, ok ? "" : "  (ниже порога или пустая, не отправляется)");
        draw_rectangle(&img, d.box.left, d.box.top, d.box.right - d.box.left, d.box.bottom - d.box.top, COLOR_GREEN, 2);
    }
    std::string out = "logs/test_result.png";
    if (write_image(out.c_str(), &img) != 0) LOGI("test_image: результат с рамками сохранён в %s", out.c_str());
    else LOGW("test_image: не удалось записать %s", out.c_str());
    free(img.virt_addr);
    return 0;
}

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
    const int RECONNECT_DELAY_S = cfg.reconnect_s;  // пауза перед повторным подключением (config.yml: reconnect_s)
    setvbuf(stdout, nullptr, _IOLBF, 0);
    LogInit(cfg.log_file);
    LOGI("===== запуск rknn_rtsp_detector, pid=%d, папка=%s, журнал=%s =====", (int)getpid(), dir.c_str(),
         cfg.log_file.empty() ? "(только консоль)" : cfg.log_file.c_str());
    LOGI("настройки: rtsp=%s udp=%s:%d model=%s conf=%.2f tcp=%d verbose=%d reconnect=%d с", rtsp.c_str(), cfg.udp_ip.c_str(),
         cfg.udp_port, model.c_str(), conf, (int)tcp, (int)verbose, cfg.reconnect_s);
    LOGI("кадр для модели: %dx%d (поток с камеры масштабируется в GStreamer)", FRAME_W, FRAME_H);
    if (cfg.rtsp_user.empty()) LOGW("авторизация RTSP: не задана (если камера требует логин, будет ошибка 401)");
    else LOGI("авторизация RTSP: пользователь %s, пароль задан", cfg.rtsp_user.c_str());

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    UdpSender sender;
    if (!sender.Open(cfg.udp_ip, cfg.udp_port)) return 1;

    rknn_app_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    init_post_process();  // читает ./model/coco_80_labels_list.txt относительно текущей папки
    if (init_yolov8_model(model.c_str(), &ctx) != 0) {
        LOGE("не удалось загрузить модель %s", model.c_str());
        return 1;
    }

    LOGI("модель загружена");
    if (!cfg.test_image.empty()) {  // режим проверки координат по картинке, без камеры
        const int rc = RunTestImage(&ctx, cfg, conf);
        release_yolov8_model(&ctx);
        return rc;
    }
    LOGI("жду видео");

    RtspSource source(rtsp, FRAME_W, FRAME_H, tcp, cfg.rtsp_user, cfg.rtsp_password);
    uint32_t frame_id = 0;
    bool opened = false;

    // счётчики: итоговые и за окно статистики (STATS_PERIOD_S)
    const double STATS_PERIOD_MS = 5000.0;
    unsigned long long total_frames = 0, total_boxes = 0, total_dgrams = 0, send_errors = 0, reconnects = 0;
    unsigned win_frames = 0, win_raw = 0, win_boxes = 0, win_dgrams = 0, win_send_err = 0;
    double win_infer_sum = 0, win_infer_max = 0;
    double win_start = NowMs(), open_time = 0, last_frame_time = 0;
    bool first_frame = true;
    int empty_windows = 0;  // подряд окон с кадрами, но без единой рамки

    // временная трассировка скорости (trace_s > 0): окно trace_s секунд после первого кадра каждого подключения
    FILE* trace = nullptr;
    bool trace_active = false;
    double trace_start = 0, prev_recv = 0, read_start = NowMs();
    long long prev_pts = -1, first_pts = -1;
    unsigned long long trace_arr0 = 0, trace_pull0 = 0;
    unsigned long long conn_id = 0, trace_frames = 0, trace_boxes = 0, trace_dgrams = 0;
    std::vector<double> tr_gap, tr_infer, tr_send, tr_ptsgap, tr_wait, tr_age, tr_dec, tr_total;


    // Итоговая сводка трассировки: вызывается в конце окна, при обрыве потока и при остановке программы
    // (раньше при обрыве внутри окна сводка терялась).
    auto finish_trace = [&](const char* reason) {
        if (!trace_active) return;
        const double dur = (last_frame_time - trace_start) / 1000.0;
        const double med_src = Percentile(tr_ptsgap, 0.5);  // типичный интервал кадров источника (PTS)
        const double src_frames = (prev_pts >= 0 && first_pts >= 0 && med_src > 0) ? (prev_pts - first_pts) / 1e6 / med_src + 1 : 0;
        const unsigned long long arr = source.ArrivedFrames() - trace_arr0, pul = source.PulledFrames() - trace_pull0;
        LOGI("ТРАССИРОВКА (%s): подключение #%llu, %.1f с, кадров %llu = %.1f к/с", reason, conn_id, dur, trace_frames,
             dur > 0 ? trace_frames / dur : 0.0);
        LOGI("ТРАССИРОВКА   ДЕКОДИРОВАНИЕ H.264 (аппаратный декодер + масштаб + RGB), мс: p50 %.1f / p95 %.1f / p99 %.1f / макс %.1f (кадров %zu)",
             Percentile(tr_dec, 0.5), Percentile(tr_dec, 0.95), Percentile(tr_dec, 0.99), Percentile(tr_dec, 1.0), tr_dec.size());
        LOGI("ТРАССИРОВКА   РАСПОЗНАВАНИЕ (подготовка + NPU + постобработка), мс: p50 %.1f / p95 %.1f / p99 %.1f / макс %.1f (кадров %zu)",
             Percentile(tr_infer, 0.5), Percentile(tr_infer, 0.95), Percentile(tr_infer, 0.99), Percentile(tr_infer, 1.0), tr_infer.size());
        LOGI("ТРАССИРОВКА   сумма на плате (декодирование + возраст кадра + распознавание + отправка), мс: p50 %.1f / p95 %.1f / макс %.1f",
             Percentile(tr_total, 0.5), Percentile(tr_total, 0.95), Percentile(tr_total, 1.0));
        LOGI("ТРАССИРОВКА   интервал между принятыми кадрами p50 %.0f / p95 %.0f / макс %.0f мс; ожидание кадра p50 %.1f / p95 %.1f мс; "
             "возраст взятого кадра p50 %.1f / p95 %.1f / макс %.1f мс", Percentile(tr_gap, 0.5), Percentile(tr_gap, 0.95),
             Percentile(tr_gap, 1.0), Percentile(tr_wait, 0.5), Percentile(tr_wait, 0.95), Percentile(tr_age, 0.5),
             Percentile(tr_age, 0.95), Percentile(tr_age, 1.0));
        LOGI("ТРАССИРОВКА   в приёмник дошло %llu кадров (%.1f к/с после декодера), взято в обработку %llu, отброшено как устаревшие %llu (%.1f%%); "
             "по PTS источника ~%.0f кадров; отправка UDP p50 %.2f / макс %.2f мс; рамок %llu (%.2f на кадр)", arr,
             dur > 0 ? arr / dur : 0.0, pul, arr - pul, arr ? 100.0 * (arr - pul) / arr : 0.0, src_frames, Percentile(tr_send, 0.5),
             Percentile(tr_send, 1.0), trace_boxes, trace_frames ? (double)trace_boxes / trace_frames : 0.0);
        if (trace) { fclose(trace); trace = nullptr; }
        trace_active = false;
        LOGI("трассировка завершена (%s), подробный CSV: logs/trace.csv; включится снова при следующем подключении", reason);
    };

    while (!g_stop) {
        const double now = NowMs();
        if (now - win_start >= STATS_PERIOD_MS) {
            const double sec = (now - win_start) / 1000.0;
            if (!opened) {
                LOGW("статистика: нет подключения к камере (переподключений: %llu)", reconnects);
            } else if (win_frames == 0) {
                LOGW("статистика: кадры не поступают уже %.0f с (подключено, но поток пуст)", sec);
            } else {
                LOGI("статистика за %.0f с: кадров %u (%.1f к/с), инференс среднее %.1f / макс %.1f мс, "
                     "объектов найдено %u, отправлено рамок %u в %u датаграммах, ошибок UDP %u; всего кадров %llu",
                     sec, win_frames, win_frames / sec, win_infer_sum / win_frames, win_infer_max, win_raw, win_boxes,
                     win_dgrams, win_send_err, total_frames);
                if (win_raw == 0) {
                    if (++empty_windows == 6)  // 30 с подряд
                        LOGW("30 с кадры идут, но модель не нашла ни одного объекта: проверьте картинку, освещение и conf=%.2f", conf);
                } else {
                    empty_windows = 0;
                }
            }
            win_frames = win_raw = win_boxes = win_dgrams = win_send_err = 0;
            win_infer_sum = win_infer_max = 0;
            win_start = now;
        }

        if (!opened) {
            if (!source.Open()) {
                LOGE("не удалось открыть поток, повтор через %d с", RECONNECT_DELAY_S);
                sleep(RECONNECT_DELAY_S);
                continue;
            }
            opened = true;
            first_frame = true;
            conn_id++;
            open_time = NowMs();
            LOGI("подключение к %s начато, жду первый кадр", rtsp.c_str());
        }

        image_buffer_t img;
        read_start = NowMs();
        if (!source.Read(&img, READ_TIMEOUT_MS)) {
            finish_trace(g_stop ? "программа остановлена" : "поток оборвался");
            if (g_stop) break;
            reconnects++;
            if (first_frame)
                LOGE("кадров нет %.1f с после подключения: камера недоступна, неверный путь/логин/пароль или не H.264. "
                     "Переподключение через %d с (попытка %llu)", (NowMs() - open_time) / 1000.0, RECONNECT_DELAY_S, reconnects);
            else
                LOGE("поток оборвался: новых кадров нет %.1f с (последний кадр %.1f с назад). Переподключение через %d с (попытка %llu)",
                     (NowMs() - read_start) / 1000.0, (NowMs() - last_frame_time) / 1000.0, RECONNECT_DELAY_S, reconnects);
            source.Close();
            opened = false;
            sleep(RECONNECT_DELAY_S);
            continue;
        }
        last_frame_time = NowMs();
        const double wait_ms = last_frame_time - read_start;  // сколько ждали кадр (приём и декодирование на плате)
        if (first_frame) {
            LOGI("первый кадр получен через %.2f с после подключения (%dx%d RGB)", (last_frame_time - open_time) / 1000.0,
                 img.width, img.height);
            source.LogInfo();
            first_frame = false;
            if (cfg.time_sync) StartTimeSync(HostFromRtspUrl(rtsp), cfg.time_sync_user, cfg.time_sync_key);
            if (cfg.trace_s > 0 && !trace_active) {
                const std::string dir = cfg.log_file.find('/') != std::string::npos
                                            ? cfg.log_file.substr(0, cfg.log_file.rfind('/') + 1) : std::string();
                const std::string path = dir + "trace.csv";
                struct stat st;
                const bool fresh = stat(path.c_str(), &st) != 0 || st.st_size == 0;
                trace = fopen(path.c_str(), "a");
                if (trace) {
                    (void)fresh;  // заголовок в начале каждого окна: формат мог измениться между версиями программы
                    fputs("wall_time;conn;frame;recv_gap_ms;pts_gap_ms;wait_ms;age_ms;dec_ms;infer_ms;send_ms;objects;boxes_sent;arrived;dropped\n", trace);
                    trace_active = true;
                    trace_start = last_frame_time;
                    prev_recv = 0;
                    prev_pts = first_pts = -1;
                    trace_frames = trace_boxes = trace_dgrams = 0;
                    tr_gap.clear(); tr_infer.clear(); tr_send.clear(); tr_ptsgap.clear(); tr_wait.clear(); tr_age.clear(); tr_dec.clear(); tr_total.clear();
                    trace_arr0 = source.ArrivedFrames(); trace_pull0 = source.PulledFrames();
                    LOGI("трассировка скорости включена на %d с: подробности в %s", cfg.trace_s, path.c_str());
                } else {
                    LOGW("трассировка: не удалось открыть %s: %s", path.c_str(), strerror(errno));
                }
            }
        }

        object_detect_result_list res;
        const double t_inf = NowMs();
        if (inference_yolov8_model(&ctx, &img, &res) != 0) {
            LOGE("ошибка инференса на кадре #%u", frame_id);
            continue;
        }
        const double infer_ms = NowMs() - t_inf;
        total_frames++;
        win_frames++;
        win_infer_sum += infer_ms;
        if (infer_ms > win_infer_max) win_infer_max = infer_ms;
        win_raw += res.count;

        std::vector<DetectionItem> items;
        for (int i = 0; i < res.count; i++) {
            const object_detect_result& d = res.results[i];
            DetectionItem it;
            if (!MakeItem(d, conf, FRAME_W, FRAME_H, &it)) continue;
            items.push_back(it);
            if (verbose)
                LOGI("#%u %s %.2f x=%d y=%d w=%d h=%d (доли кадра 0..1000)", frame_id, coco_cls_to_name(d.cls_id), d.prop,
                     it.x, it.y, it.width, it.height);
        }
        const double t_send = NowMs();
        if (!items.empty()) {
            const bool sent = sender.Send(items);
            const unsigned dgrams = (unsigned)((items.size() + 99) / 100);  // до 100 рамок в датаграмме
            total_boxes += items.size();
            win_boxes += (unsigned)items.size();
            total_dgrams += dgrams;
            win_dgrams += dgrams;
            if (!sent) {
                const int e = errno;
                send_errors++;
                win_send_err++;
                if (send_errors <= 3 || send_errors % 100 == 0)  // не засоряем журнал при постоянной ошибке
                    LOGE("отправка UDP на %s:%d не удалась: %s (ошибок всего %llu)", cfg.udp_ip.c_str(), cfg.udp_port,
                         strerror(e), send_errors);
            } else if (total_dgrams == dgrams) {
                LOGI("первая датаграмма с рамками отправлена на %s:%d (%zu рамок)", cfg.udp_ip.c_str(), cfg.udp_port, items.size());
            }
        }
        const double send_ms = NowMs() - t_send;

        if (trace_active) {
            const double gap = prev_recv > 0 ? last_frame_time - prev_recv : 0;
            const long long pts = source.LastPtsNs();
            const double pts_gap = (prev_pts >= 0 && pts >= 0) ? (pts - prev_pts) / 1e6 : 0;
            if (first_pts < 0) first_pts = pts;
            prev_recv = last_frame_time;
            prev_pts = pts;
            if (trace) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                struct tm tmv;
                localtime_r(&ts.tv_sec, &tmv);
                char stamp[40];
                strftime(stamp, sizeof(stamp), "%H:%M:%S", &tmv);
                fprintf(trace, "%s.%03ld;%llu;%u;%.1f;%.1f;%.1f;%.1f;%.1f;%.1f;%.2f;%d;%zu;%llu;%llu\n", stamp, ts.tv_nsec / 1000000L, conn_id,
                        frame_id, gap, pts_gap, wait_ms, source.LastAgeMs(), source.LastDecodeMs(), infer_ms, send_ms, res.count, items.size(),
                        source.ArrivedFrames() - trace_arr0, (source.ArrivedFrames() - trace_arr0) - (source.PulledFrames() - trace_pull0));
            }
            trace_frames++;
            trace_boxes += items.size();
            if (gap > 0) tr_gap.push_back(gap);
            if (pts_gap > 0) tr_ptsgap.push_back(pts_gap);
            tr_wait.push_back(wait_ms);
            tr_age.push_back(source.LastAgeMs());
            if (source.LastDecodeMs() >= 0) tr_dec.push_back(source.LastDecodeMs());
            tr_infer.push_back(infer_ms);
            if (source.LastDecodeMs() >= 0) tr_total.push_back(source.LastDecodeMs() + source.LastAgeMs() + infer_ms + send_ms);
            tr_send.push_back(send_ms);

            if (NowMs() - trace_start >= cfg.trace_s * 1000.0) finish_trace("окно закончилось");
        }
        frame_id++;
    }

    finish_trace("программа остановлена");
    if (trace) fclose(trace);
    LOGI("остановка: кадров %llu, рамок отправлено %llu в %llu датаграммах, ошибок UDP %llu, переподключений %llu",
         total_frames, total_boxes, total_dgrams, send_errors, reconnects);
    source.Close();
    release_yolov8_model(&ctx);
    deinit_post_process();
    return 0;
}
