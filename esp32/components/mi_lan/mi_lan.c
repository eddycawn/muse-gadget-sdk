// mi-gadget: núcleo de lan.udp (validación e intercambio). Solo sockets BSD,
// para que también compile en la Mac: test/host_test.c lo prueba contra focos reales.

#include "mi_lan.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>

static bool port_allowed(uint16_t port, const char *allowed)
{
    if (!allowed) return false;
    const char *p = allowed;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        char *end;
        long v = strtol(p, &end, 10);
        if (end == p) return false;          // lista mal formada: nada permitido
        if (v == port) return true;
        p = end;
    }
    return false;
}

const char *mi_lan_check(const mi_lan_net_t *net, uint32_t dest, bool broadcast,
                         uint16_t port, const char *allowed_ports, uint32_t *out)
{
    if (!net || !net->ip || net->mask == 0 || net->mask == 0xFFFFFFFFu) {
        return "sin red local (Wi-Fi sin IP)";
    }
    if (!port_allowed(port, allowed_ports)) {
        return "puerto no permitido (CONFIG_MI_LAN_UDP_PORTS)";
    }
    uint32_t netaddr = net->ip & net->mask;
    uint32_t bcast = netaddr | ~net->mask;
    if (broadcast || dest == bcast || dest == 0xFFFFFFFFu) {
        if (dest && dest != bcast && dest != 0xFFFFFFFFu) {
            return "broadcast solo al de la subred";
        }
        *out = bcast;
        return NULL;
    }
    if ((dest & net->mask) != netaddr) return "fuera de la red local";
    if (dest == netaddr) return "dirección de red";
    if (dest == net->ip) return "es la propia placa";
    *out = dest;
    return NULL;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int mi_lan_exchange(const mi_lan_net_t *net, uint32_t dest, bool broadcast, uint16_t port,
                    const uint8_t *payload, size_t len, int timeout_ms,
                    mi_lan_reply_t *replies, int max_replies, const char **err)
{
    *err = NULL;
    if (len == 0 || len > MI_LAN_MAX_PAYLOAD) {
        *err = "payload vacío o mayor a 1024 bytes";
        return -1;
    }
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) {
        *err = "no hay sockets libres";
        return -1;
    }
    if (broadcast) {
        int on = 1;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    }
    struct sockaddr_in to = { 0 };
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(dest);
    if (sendto(s, payload, len, 0, (struct sockaddr *)&to, sizeof(to)) != (ssize_t)len) {
        *err = "sendto falló";
        close(s);
        return -1;
    }

    uint32_t netaddr = net->ip & net->mask;
    int n = 0;
    int64_t deadline = now_ms() + timeout_ms;
    while (n < max_replies) {
        int64_t left = deadline - now_ms();
        if (left <= 0) break;
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(s, &rd);
        struct timeval tv = { .tv_sec = (time_t)(left / 1000), .tv_usec = (suseconds_t)((left % 1000) * 1000) };
        int r = select(s + 1, &rd, NULL, NULL, &tv);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        ssize_t got = recvfrom(s, replies[n].data, MI_LAN_MAX_REPLY, 0, (struct sockaddr *)&from, &flen);
        if (got < 0) break;
        uint32_t src = ntohl(from.sin_addr.s_addr);
        bool ok = broadcast ? ((src & net->mask) == netaddr && src != net->ip) : src == dest;
        if (!ok) continue;                    // de otro equipo: se ignora
        replies[n].ip = src;
        replies[n].port = ntohs(from.sin_port);
        replies[n].len = (size_t)got;
        n++;
    }
    close(s);
    return n;
}
