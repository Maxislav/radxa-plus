#include "udp_sender.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "log.h"

UdpSender::~UdpSender()
{
    if (fd_ >= 0) close(fd_);
}

bool UdpSender::Open(const std::string& ip, int port)
{
    addr_.sin_family = AF_INET;
    addr_.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip.c_str(), &addr_.sin_addr) != 1) {
        LOGE("неверный IP получателя: %s", ip.c_str());
        return false;
    }
    fd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ < 0) {
        LOGE("socket: %s", strerror(errno));
        return false;
    }
    return true;
}

static void put_be16(std::vector<uint8_t>& b, uint16_t v)
{
    b.push_back(v >> 8);
    b.push_back(v & 0xff);
}

bool UdpSender::Send(const std::vector<DetectionItem>& items)
{
    bool ok = true;
    for (size_t start = 0; start < items.size(); start += kMaxPerDatagram) {
        const size_t end = start + kMaxPerDatagram < items.size() ? start + kMaxPerDatagram : items.size();
        std::vector<uint8_t> b;
        b.reserve((end - start) * kRecordSize);
        for (size_t i = start; i < end; i++) {
            put_be16(b, items[i].x);
            put_be16(b, items[i].y);
            put_be16(b, items[i].width);
            put_be16(b, items[i].height);
            put_be16(b, items[i].class_id);
            put_be16(b, items[i].confidence);
        }
        ssize_t r = sendto(fd_, b.data(), b.size(), 0, (const sockaddr*)&addr_, sizeof(addr_));
        if (r != (ssize_t)b.size()) ok = false;
    }
    return ok;
}
