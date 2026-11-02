#pragma once

#include <stdint.h>
#include "lwip/inet.h"

typedef struct { uint32_t addr; } ip4_addr_t;
typedef struct {
    union { ip4_addr_t ip4; } u_addr;
    uint8_t type;
} ip_addr_t;

#define IPADDR_TYPE_V4 0
#define IPADDR_TYPE_V6 6
#define IP_IS_V4(ip) ((ip)->type == IPADDR_TYPE_V4)
#define IP_IS_V4_VAL(ip) ((ip).type == IPADDR_TYPE_V4)
#define ip_2_ip4(ip) (&(ip)->u_addr.ip4)
#define ip4_addr_get_u32(ip) ((ip)->addr)
#define ip4_addr_set_u32(ip, value) ((ip)->addr = (value))
#define ip_addr_set_ip4_u32(ip, value) do { \
    (ip)->u_addr.ip4.addr = (value); (ip)->type = IPADDR_TYPE_V4; \
} while (0)
#define ip_addr_set_ip4_u32_val(ip, value) ip_addr_set_ip4_u32(&(ip), value)
#define ip_addr_isany_val(ip) ((ip).u_addr.ip4.addr == 0)
#define ip4_addr_isany_val(ip) ((ip).addr == 0)
#define ip_addr_copy(dest, src) ((dest) = (src))
int ipaddr_aton(const char *text, ip_addr_t *address);
int ip4addr_aton(const char *text, ip4_addr_t *address);
