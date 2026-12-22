// Журнал: каждая строка с датой и временем пишется в файл (с ротацией) и дублируется в консоль.
// INFO идёт в stdout, WARN и ERROR в stderr (как раньше printf/fprintf), поэтому systemd и ssh видят то же самое.
#ifndef LOG_H_
#define LOG_H_

#include <string>

// path: файл журнала (относительно текущей папки; папка создаётся). Пустая строка: только консоль.
// Если файл открыть не удалось, программа продолжает работать и пишет только в консоль.
void LogInit(const std::string& path);

enum LogLevel { LOG_INFO = 0, LOG_WARN = 1, LOG_ERROR = 2 };

void Logf(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

#define LOGI(...) Logf(LOG_INFO, __VA_ARGS__)
#define LOGW(...) Logf(LOG_WARN, __VA_ARGS__)
#define LOGE(...) Logf(LOG_ERROR, __VA_ARGS__)

#endif
