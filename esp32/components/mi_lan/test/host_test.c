// Prueba en la Mac: cc -I include mi_lan.c test/host_test.c -o /tmp/x && /tmp/x <ip-mac> <mascara> <ip-foco>
// Solo manda getPilot (lectura) a focos WiZ.
#include "mi_lan.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

static uint32_t ip(const char *s) { return ntohl(inet_addr(s)); }

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "uso: %s ip-mac mascara ip-foco\n", argv[0]); return 2; }
    mi_lan_net_t net = { ip(argv[1]), ip(argv[2]) };
    uint32_t out; const char *e; int fails = 0;
#define EXPECT(cond, msg) do { if (!(cond)) { printf("FALLA: %s\n", msg); fails++; } else printf("ok: %s\n", msg); } while (0)
    EXPECT(mi_lan_check(&net, ip("8.8.8.8"), false, 38899, "38899", &out) != NULL, "rechaza fuera de la red");
    EXPECT(mi_lan_check(&net, ip(argv[3]), false, 22, "38899", &out) != NULL, "rechaza puerto no permitido");
    EXPECT(mi_lan_check(&net, net.ip, false, 38899, "38899", &out) != NULL, "rechaza la propia IP");
    EXPECT(mi_lan_check(&net, net.ip & net.mask, false, 38899, "38899", &out) != NULL, "rechaza dirección de red");
    EXPECT(mi_lan_check(&net, 0, true, 38899, "80, 38899", &out) == NULL && out == ((net.ip & net.mask) | ~net.mask), "broadcast de subred");
    EXPECT(mi_lan_check(&net, ip(argv[3]), false, 38899, "38899", &out) == NULL && out == ip(argv[3]), "acepta foco");

    static mi_lan_reply_t r[MI_LAN_MAX_REPLIES];
    const char *q = "{\"method\":\"getPilot\",\"params\":{}}";
    int n = mi_lan_exchange(&net, ip(argv[3]), false, 38899, (const uint8_t *)q, strlen(q), 1500, r, 1, &e);
    printf("unicast: %d respuesta(s) %s\n", n, e ? e : "");
    if (n > 0) printf("  %s -> %.*s\n", inet_ntoa((struct in_addr){ htonl(r[0].ip) }), (int)r[0].len, r[0].data);
    EXPECT(n == 1, "unicast responde");
    mi_lan_check(&net, 0, true, 38899, "38899", &out);
    n = mi_lan_exchange(&net, out, true, 38899, (const uint8_t *)q, strlen(q), 2000, r, MI_LAN_MAX_REPLIES, &e);
    printf("broadcast: %d respuesta(s) %s\n", n, e ? e : "");
    for (int i = 0; i < n; i++) printf("  %s\n", inet_ntoa((struct in_addr){ htonl(r[i].ip) }));
    EXPECT(n >= 1, "broadcast encuentra focos");
    return fails ? 1 : 0;
}
