// Синхронизация часов: после каждого успешного подключения к камере выставляет время камеры по часам платы,
// чтобы отметки времени в журналах платы и камеры (msposd) можно было сравнивать.
// Работает в фоне (скрипт time_sync.sh через ssh), обработку кадров не задерживает.
#ifndef TIME_SYNC_H_
#define TIME_SYNC_H_

#include <string>

// host: адрес камеры (из rtsp_url), user и key: параметры ssh. Возвращается сразу. false: не удалось запустить процесс.
bool StartTimeSync(const std::string& host, const std::string& user, const std::string& key);

// Хост из rtsp://[user[:pass]@]host[:port]/path ("" если не разобрался).
std::string HostFromRtspUrl(const std::string& url);

#endif
