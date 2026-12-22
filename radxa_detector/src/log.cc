#include "log.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static FILE* g_file = nullptr;
static std::string g_path;
static long g_bytes = 0;
static const long kMaxBytes = 5L * 1024 * 1024;  // при превышении файл переименовывается в <имя>.1 (старый .1 затирается)

static void OpenFile()
{
    g_file = fopen(g_path.c_str(), "a");
    if (!g_file) {
        fprintf(stderr, "журнал: не удалось открыть %s: %s (пишу только в консоль)\n", g_path.c_str(), strerror(errno));
        return;
    }
    setvbuf(g_file, nullptr, _IOLBF, 0);
    fseek(g_file, 0, SEEK_END);
    g_bytes = ftell(g_file);
}

static void Rotate()
{
    if (g_file) {
        fclose(g_file);
        g_file = nullptr;
    }
    std::string old = g_path + ".1";
    rename(g_path.c_str(), old.c_str());
    OpenFile();
}

void LogInit(const std::string& path)
{
    g_path = path;
    if (path.empty()) return;
    size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash > 0) mkdir(path.substr(0, slash).c_str(), 0755);  // одна вложенная папка
    OpenFile();
    if (g_file && g_bytes > kMaxBytes) Rotate();
}

void Logf(LogLevel level, const char* fmt, ...)
{
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tmv;
    localtime_r(&ts.tv_sec, &tmv);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tmv);

    static const char* names[] = {"INFO ", "WARN ", "ERROR"};
    char line[1200];
    int n = snprintf(line, sizeof(line), "%s.%03ld [%s] %s\n", stamp, ts.tv_nsec / 1000000L, names[level], msg);
    if (n < 0) return;

    fputs(line, level == LOG_INFO ? stdout : stderr);
    if (level == LOG_INFO) fflush(stdout);
    if (g_file) {
        fputs(line, g_file);
        g_bytes += n;
        if (g_bytes > kMaxBytes) Rotate();
    }
}
