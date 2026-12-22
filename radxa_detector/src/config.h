// Настройки из YAML-файла. Поддерживается плоский формат "ключ: значение" (комментарии #, значения в кавычках),
// без вложенности и списков: этого достаточно для настроек и не тянет внешние библиотеки.
#ifndef CONFIG_H_
#define CONFIG_H_

#include <string>

struct Config {
    std::string rtsp_url;                       // обязательно: rtsp://192.168.1.10/stream=1
    std::string udp_ip;                         // обязательно: IP получателя рамок
    int udp_port = 0;                           // обязательно: порт получателя (msposd-plus: 5001)
    std::string model = "model/yolov8n_480.rknn";  // путь к .rknn (относительно папки программы)
    float conf = 0.25f;                         // минимальная уверенность (0..1)
    bool tcp = false;                           // RTSP через TCP
    bool verbose = false;                       // печатать каждую рамку
    int reconnect_s = 5;                        // пауза перед повторным подключением к камере, секунд (1..300)
    int trace_s = 0;                            // временная трассировка скорости: секунд после первого кадра каждого подключения, 0 = выкл
    std::string test_image;                     // проверка координат: PNG/JPG 480x270; программа обработает картинку и завершится
    bool time_sync = false;                     // после каждого успешного подключения выставлять часы камеры по часам платы (ssh)
    std::string time_sync_user = "root";        // пользователь ssh на камере
    std::string time_sync_key = "ssh/id_ed25519";  // приватный ключ ssh для камеры (относительно папки программы)
    std::string log_file = "logs/detector.log"; // файл журнала (относительно папки программы); пусто: только консоль
    std::string rtsp_user;                      // логин камеры (из .env или переменной RTSP_USER), необязательно
    std::string rtsp_password;                  // пароль камеры (RTSP_PASSWORD), в config.yml не хранится
};

// Читает и проверяет файл. false: ошибка, причина в *err.
bool LoadConfig(const std::string& path, Config* cfg, std::string* err);

// Логин и пароль RTSP: сначала переменные окружения RTSP_USER и RTSP_PASSWORD, затем файл .env
// (строки KEY=VALUE). Отсутствие файла не ошибка (камера без авторизации). Логин без пароля или
// наоборот считается ошибкой. Пароль нигде не печатается.
bool LoadCredentials(const std::string& env_path, Config* cfg, std::string* err);

#endif
