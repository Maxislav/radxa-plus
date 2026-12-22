#include "config.h"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

static std::string Trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Значение: убирает кавычки или комментарий " # ..." (только для значений без кавычек).
static std::string ParseValue(const std::string& raw)
{
    std::string v = Trim(raw);
    if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'')) {
        size_t end = v.find(v[0], 1);
        if (end != std::string::npos) return v.substr(1, end - 1);
    }
    size_t c = v.find(" #");
    if (c == std::string::npos) c = v.find("\t#");
    if (c != std::string::npos) v = Trim(v.substr(0, c));
    return v;
}

// Числа и bool без atoi/strtol: при glibc хоста >= 2.38 они тянут GLIBC_2.38, и бинарник не запустится на старой плате.
template <typename T>
static bool ParseNum(const std::string& s, T* out)
{
    std::istringstream in(s);
    T v{};
    if (!(in >> v) || !(in >> std::ws).eof()) return false;
    *out = v;
    return true;
}

static bool ParseBool(const std::string& s, bool* out)
{
    if (s == "true" || s == "yes" || s == "on" || s == "1") { *out = true; return true; }
    if (s == "false" || s == "no" || s == "off" || s == "0") { *out = false; return true; }
    return false;
}

bool LoadConfig(const std::string& path, Config* cfg, std::string* err)
{
    std::ifstream f(path.c_str());
    if (!f) {
        *err = "не удалось открыть файл настроек: " + path;
        return false;
    }

    std::map<std::string, std::string> kv;
    std::string line;
    int lineno = 0;
    while (std::getline(f, line)) {
        lineno++;
        std::string t = Trim(line);
        if (t.empty() || t[0] == '#' || t == "---") continue;
        size_t colon = t.find(':');
        if (colon == std::string::npos) {
            *err = path + ":" + std::to_string(lineno) + ": ожидается 'ключ: значение'";
            return false;
        }
        std::string key = Trim(t.substr(0, colon));
        if (key.empty() || key.find_first_of(" \t") != std::string::npos) {
            *err = path + ":" + std::to_string(lineno) + ": ожидается 'ключ: значение' (после ключа нужно двоеточие)";
            return false;
        }
        kv[key] = ParseValue(t.substr(colon + 1));
    }

    Config c;
    for (std::map<std::string, std::string>::const_iterator it = kv.begin(); it != kv.end(); ++it) {
        const std::string& k = it->first;
        const std::string& v = it->second;
        bool ok = true;
        if (k == "rtsp_url") c.rtsp_url = v;
        else if (k == "udp_ip") c.udp_ip = v;
        else if (k == "udp_port") ok = ParseNum<int>(v, &c.udp_port);
        else if (k == "model") c.model = v;
        else if (k == "conf") ok = ParseNum<float>(v, &c.conf);
        else if (k == "tcp") ok = ParseBool(v, &c.tcp);
        else if (k == "verbose") ok = ParseBool(v, &c.verbose);
        else if (k == "log_file") c.log_file = v;
        else if (k == "reconnect_s") ok = ParseNum<int>(v, &c.reconnect_s);
        else if (k == "trace_s") ok = ParseNum<int>(v, &c.trace_s);
        else if (k == "test_image") c.test_image = v;
        else if (k == "time_sync") ok = ParseBool(v, &c.time_sync);
        else if (k == "time_sync_user") c.time_sync_user = v;
        else if (k == "time_sync_key") c.time_sync_key = v;
        else fprintf(stderr, "предупреждение: неизвестная настройка '%s' в %s проигнорирована\n", k.c_str(), path.c_str());
        if (!ok) {
            *err = "неверное значение настройки " + k + ": '" + v + "'";
            return false;
        }
    }

    if (c.rtsp_url.empty() || c.udp_ip.empty() || c.udp_port == 0) {
        *err = "в " + path + " обязательны rtsp_url, udp_ip и udp_port";
        return false;
    }
    if (c.rtsp_url.compare(0, 7, "rtsp://") != 0 && c.rtsp_url.compare(0, 8, "rtsps://") != 0) {
        *err = "rtsp_url должен начинаться с rtsp://";
        return false;
    }
    if (c.rtsp_url.find('"') != std::string::npos || c.rtsp_url.find('\n') != std::string::npos) {
        *err = "rtsp_url содержит недопустимые символы";
        return false;
    }
    if (c.udp_port < 1 || c.udp_port > 65535) {
        *err = "udp_port должен быть от 1 до 65535";
        return false;
    }
    if (c.trace_s < 0 || c.trace_s > 3600) {
        *err = "trace_s должен быть от 0 до 3600";
        return false;
    }
    if (c.reconnect_s < 1 || c.reconnect_s > 300) {
        *err = "reconnect_s должен быть от 1 до 300";
        return false;
    }
    if (c.conf < 0.0f || c.conf > 1.0f) {
        *err = "conf должен быть от 0 до 1";
        return false;
    }
    *cfg = c;
    return true;
}

// Значение из .env: кавычки убираются, но '#' внутри пароля сохраняется (комментарии только на отдельной строке).
static std::string EnvValue(const std::string& raw)
{
    std::string v = Trim(raw);
    if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v[v.size() - 1] == v[0]) return v.substr(1, v.size() - 2);
    return v;
}

bool LoadCredentials(const std::string& env_path, Config* cfg, std::string* err)
{
    std::string user, pass;
    bool have_user = false, have_pass = false;

    std::ifstream f(env_path.c_str());
    if (f) {
        struct stat st;
        if (stat(env_path.c_str(), &st) == 0 && (st.st_mode & 077) != 0)
            fprintf(stderr, "предупреждение: %s доступен другим пользователям, выполните chmod 600 %s\n", env_path.c_str(), env_path.c_str());
        std::string line;
        while (std::getline(f, line)) {
            std::string t = Trim(line);
            if (t.empty() || t[0] == '#') continue;
            if (t.compare(0, 7, "export ") == 0) t = Trim(t.substr(7));
            size_t eq = t.find('=');
            if (eq == std::string::npos) continue;
            std::string key = Trim(t.substr(0, eq));
            std::string val = EnvValue(t.substr(eq + 1));
            if (key == "RTSP_USER") { user = val; have_user = true; }
            else if (key == "RTSP_PASSWORD") { pass = val; have_pass = true; }
        }
    }

    // переменные окружения (например, заданные systemd) важнее файла
    const char* eu = getenv("RTSP_USER");
    const char* ep = getenv("RTSP_PASSWORD");
    if (eu) { user = eu; have_user = true; }
    if (ep) { pass = ep; have_pass = true; }

    if (user.empty()) have_user = false;
    if (pass.empty()) have_pass = false;
    if (have_user != have_pass) {
        *err = std::string("нужно задать и RTSP_USER, и RTSP_PASSWORD (задан только ") + (have_user ? "логин" : "пароль") + ")";
        return false;
    }
    cfg->rtsp_user = user;
    cfg->rtsp_password = pass;
    return true;
}
