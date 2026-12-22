#include "time_sync.h"

#include <errno.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "log.h"

std::string HostFromRtspUrl(const std::string& url)
{
    size_t p = url.find("://");
    if (p == std::string::npos) return "";
    std::string rest = url.substr(p + 3);
    size_t slash = rest.find('/');
    if (slash != std::string::npos) rest = rest.substr(0, slash);
    size_t at = rest.rfind('@');
    if (at != std::string::npos) rest = rest.substr(at + 1);
    size_t colon = rest.find(':');
    if (colon != std::string::npos) rest = rest.substr(0, colon);
    return rest;
}

bool StartTimeSync(const std::string& host, const std::string& user, const std::string& key)
{
    if (host.empty()) {
        LOGW("синхронизация времени: не удалось определить адрес камеры из rtsp_url");
        return false;
    }
    // двойной fork: процесс-внук отсоединяется от нас, зомби не остаётся, ждать его не нужно
    pid_t pid = fork();
    if (pid < 0) {
        LOGE("синхронизация времени: fork: %s", strerror(errno));
        return false;
    }
    if (pid == 0) {
        pid_t pid2 = fork();
        if (pid2 != 0) _exit(0);
        setsid();
        execl("/bin/sh", "sh", "./time_sync.sh", host.c_str(), user.c_str(), key.c_str(), (char*)nullptr);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    LOGI("синхронизация времени камеры запущена в фоне (подробности в logs/time_sync.log)");
    return true;
}
