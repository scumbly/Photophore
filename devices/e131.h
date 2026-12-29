// SPDX-License-Identifier: GPL-2.0-or-later
// Sends E1.31 (DMX over a network, also called sACN), as laid out in ANSI E1.31. OpenRGB's driver
// includes this in place of libe131, whose Apache license can't be combined with GPL-2.0-only files.
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef sockaddr_in e131_addr_t;
static const uint16_t E131_DEFAULT_PORT = 5568;

#pragma pack(push, 1)
struct e131_packet_t {                       // every number is big-endian
    struct {
        uint16_t preamble, postamble;
        char     id[12];
        uint16_t length;
        uint32_t vector;
        uint8_t  sender[16];
    } root;
    struct {
        uint16_t length;
        uint32_t vector;
        char     source[64];
        uint8_t  priority;
        uint16_t sync;
        uint8_t  seq_number, options;
        uint16_t universe;
    } frame;
    struct {
        uint16_t length;
        uint8_t  vector, type;
        uint16_t first, step, count;
        uint8_t  prop_val[513];              // a start code of 0, then the channels
    } dmp;
};
#pragma pack(pop)
static_assert(sizeof(e131_packet_t) == 638, "E1.31 packet layout");

inline int e131_pkt_init(e131_packet_t* p, uint16_t universe, uint16_t channels) {
    memset(p, 0, sizeof *p);
    if (universe < 1 || universe > 63999 || channels < 1 || channels > 512) return -1;
    // Each length counts from its own field to the end of the packet, under a fixed top nibble of 7.
    const size_t end = offsetof(e131_packet_t, dmp.prop_val) + 1 + channels;
    auto length = [&](size_t from) { return htons((uint16_t)(0x7000 | (end - from))); };
    static const uint8_t sender[16] = { 0x64, 0xC6, 0xD5, 0x1D, 0x8B, 0x53, 0x41, 0x1B, 0xA0, 0xFB, 0xBB, 0x78, 0x75, 0xF5, 0xF1, 0x35 };
    p->root.preamble = htons(16);
    memcpy(p->root.id, "ASC-E1.17\0\0", 12);
    p->root.length = length(offsetof(e131_packet_t, root.length));
    p->root.vector = htonl(4);
    memcpy(p->root.sender, sender, 16);
    p->frame.length = length(offsetof(e131_packet_t, frame));
    p->frame.vector = htonl(2);
    memcpy(p->frame.source, "Photophore", 11);
    p->frame.priority = 100;
    p->frame.universe = htons(universe);
    p->dmp.length = length(offsetof(e131_packet_t, dmp));
    p->dmp.vector = 2;
    p->dmp.type = 0xA1;
    p->dmp.step = htons(1);
    p->dmp.count = htons(channels + 1);
    return 0;
}

inline int e131_socket() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return -1;
    return (int)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
}

inline int e131_unicast_dest(e131_addr_t* to, const char* host, uint16_t port) {
    memset(to, 0, sizeof *to);
    addrinfo want = {}, *found = nullptr;
    want.ai_family = AF_INET;
    want.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, nullptr, &want, &found) || !found) return -1;
    memcpy(to, found->ai_addr, sizeof *to);
    to->sin_port = htons(port);
    freeaddrinfo(found);
    return 0;
}

inline int e131_multicast_dest(e131_addr_t* to, uint16_t universe, uint16_t port) {
    memset(to, 0, sizeof *to);
    if (universe < 1 || universe > 63999) return -1;
    to->sin_family = AF_INET;
    to->sin_port = htons(port);
    to->sin_addr.s_addr = htonl(0xEFFF0000u | universe);         // 239.255.x.x
    return 0;
}

inline int e131_send(int s, const e131_packet_t* p, const e131_addr_t* to) {
    if (!p->root.length || !to->sin_family) return -1;           // wasn't set up
    const int size = (int)offsetof(e131_packet_t, dmp.prop_val) + ntohs(p->dmp.count);
    return sendto((SOCKET)s, (const char*)p, size, 0, (const sockaddr*)to, sizeof *to);
}
