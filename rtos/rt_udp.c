/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include <stdbool.h>

#include "rtos.h"
#include "virtio.h"

/* Socket server owns both queues and the port table. Used rings are polled
 * from the receive syscall. The peer uses the Linux virtio-net IRQ. */
#define NET_BASE (VIRTIO_BASE + 0x1000UL)
#define NET_QUEUE_SEL 0x30u
#define NET_HEADER 10u
#define NET_FRAME 1526u
#define ETH_HEADER 14u
#define IPV4_HEADER 20u
#define UDP_HEADER 8u
#define UDP_SOCKETS 4u
#define UDP_RX_RING 8u
#define UDP_WIRE_SIZE (IPV4_HEADER + UDP_HEADER)
#define UDP_NO_RX (-ES_EAGAIN)

struct net_ring {
    struct vq_desc desc[VRING_NUM];
    volatile struct vq_avail avail;
    volatile struct vq_used used __attribute__((aligned(4096)));
} __attribute__((aligned(4096)));

static struct net_ring tx, rx;
static u8 tx_buffer[NET_HEADER + NET_FRAME];
static u8 rx_buffer[VRING_NUM][NET_HEADER + NET_FRAME];
static u16 rx_used;
static bool net_up;
static const u8 self_mac[6] = {0x52, 0x55, 0x0a, 0, 1, 0x58};
static const u8 peer_mac[6] = {0x52, 0x55, 0x0a, 0, 2, 0x58};
static const u8 self_ip[4] = {10, 0, 0, 1};
static const u8 peer_ip[4] = {10, 0, 0, 2};

struct udp_rx_slot {
    u16 bytes;
    struct rt_udp_packet packet;
};

struct udp_socket {
    u32 refs;
    u16 port;
    u16 rx_head;
    u16 rx_tail;
    u16 rx_count;
    struct udp_rx_slot rx_ring[UDP_RX_RING];
};

static struct udp_socket sockets[UDP_SOCKETS];

static void copy_bytes(void *dst, const void *src, u32 n)
{
    u8 *d = dst;
    const u8 *s = src;

    for (u32 i = 0; i < n; ++i)
        d[i] = s[i];
}

static bool equal_bytes(const u8 *a, const u8 *b, u32 n)
{
    for (u32 i = 0; i < n; ++i)
        if (a[i] != b[i])
            return false;
    return true;
}

static u16 get16(const u8 *p)
{
    return (u16)((u16)p[0] << 8 | p[1]);
}

static void put16(u8 *p, u16 v)
{
    p[0] = (u8)(v >> 8);
    p[1] = (u8)v;
}

static u16 checksum(const u8 *p, u32 len, u32 sum)
{
    while (len >= 2) {
        sum += get16(p);
        p += 2;
        len -= 2;
    }
    if (len)
        sum += (u32)p[0] << 8;
    while (sum >> 16)
        sum = (sum & 0xffffu) + (sum >> 16);
    return (u16)~sum;
}

static u32 udp_seed(const u8 *ip, u16 len)
{
    return (u32)get16(ip + 12) + get16(ip + 14) + get16(ip + 16) +
           get16(ip + 18) + 17u + len;
}

static u32 net_read(u32 offset)
{
    u32 val;

    __asm__ volatile("ldr %w0, [%1]" : "=r"(val)
                     : "r"(NET_BASE + offset) : "memory");
    return val;
}

static void net_write(u32 offset, u32 val)
{
    __asm__ volatile("str %w0, [%1]" :: "r"(val), "r"(NET_BASE + offset)
                     : "memory");
}

static void net_queue(u32 id, struct net_ring *ring)
{
    net_write(NET_QUEUE_SEL, id);
    net_write(VR_QUEUE_NUM, VRING_NUM);
    net_write(VR_QUEUE_ALIGN, 4096u);
    net_write(VR_QUEUE_PFN, (u32)((u64)ring >> 12));
}

static int net_open(void)
{
    if (net_read(VR_MAGIC) != VIRTIO_MAGIC ||
        net_read(VR_VERSION) != VIRTIO_VERSION || net_read(VR_DEVICE_ID) != 1)
        return -19; /* ENODEV */
    net_write(VR_STATUS, 0);
    fd_zero(&rx, sizeof(rx));
    fd_zero(&tx, sizeof(tx));
    rx_used = 0;
    for (u16 i = 0; i < VRING_NUM; ++i) {
        rx.desc[i].addr = (u64)rx_buffer[i];
        rx.desc[i].len = sizeof(rx_buffer[i]);
        rx.desc[i].flags = 2; /* Device writes the receive buffer. */
        rx.avail.ring[i] = i;
    }
    rx.avail.idx = VRING_NUM;
    tx.desc[0].addr = (u64)tx_buffer;
    net_write(VR_STATUS, ST_ACKNOWLEDGE | ST_DRIVER);
    net_write(VR_DRV_FEATURES, 0);
    net_queue(0, &rx);
    net_queue(1, &tx);
    __asm__ volatile("dmb ishst" ::: "memory");
    net_write(VR_STATUS, ST_ACKNOWLEDGE | ST_DRIVER | ST_DRIVER_OK);
    return 0;
}

static int net_send(const u8 *frame, u32 len)
{
    u16 next = tx.avail.idx;

    if (tx.used.idx != next)
        return -ES_EAGAIN;
    __asm__ volatile("dmb ishld" ::: "memory");
    fd_zero(tx_buffer, NET_HEADER);
    copy_bytes(tx_buffer + NET_HEADER, frame, len);
    tx.desc[0].len = NET_HEADER + len;
    tx.avail.ring[next & VRING_MASK] = 0;
    __asm__ volatile("dmb ishst" ::: "memory");
    tx.avail.idx = (u16)(next + 1u);
    __asm__ volatile("dmb ishst" ::: "memory");
    net_write(VR_QUEUE_NOTIFY, 1);
    return 0;
}

static void ethernet(u8 *frame, u16 type)
{
    copy_bytes(frame, peer_mac, 6);
    copy_bytes(frame + 6, self_mac, 6);
    put16(frame + 12, type);
}

static void arp_reply(const u8 *arp, u32 len)
{
    u8 frame[ETH_HEADER + 28];
    u8 *out = frame + ETH_HEADER;

    if (len < 28 || get16(arp) != 1 || get16(arp + 2) != 0x0800 ||
        arp[4] != 6 || arp[5] != 4 || get16(arp + 6) != 1 ||
        !equal_bytes(arp + 8, peer_mac, 6) ||
        !equal_bytes(arp + 14, peer_ip, 4) ||
        !equal_bytes(arp + 24, self_ip, 4))
        return;
    ethernet(frame, 0x0806);
    copy_bytes(out, arp, 6);
    put16(out + 6, 2);
    copy_bytes(out + 8, self_mac, 6);
    copy_bytes(out + 14, self_ip, 4);
    copy_bytes(out + 18, peer_mac, 6);
    copy_bytes(out + 24, peer_ip, 4);
    (void)net_send(frame, sizeof(frame));
}

static struct udp_socket *socket_at_port(u16 port)
{
    for (u32 i = 0; i < UDP_SOCKETS; ++i)
        if (sockets[i].refs && sockets[i].port == port)
            return &sockets[i];
    return NULL;
}

static void enqueue_rx(struct udp_socket *socket, const u8 src_ip[4],
                       u16 src_port, const u8 *data, u16 len)
{
    struct udp_rx_slot *slot;

    /* A full ring retains its queued datagrams. */
    if (!socket || socket->rx_count == UDP_RX_RING)
        return;
    slot = &socket->rx_ring[socket->rx_tail];
    fd_zero(slot, sizeof(*slot));
    slot->packet.addr.family = 2;
    put16(slot->packet.addr.port, src_port);
    copy_bytes(slot->packet.addr.ip, src_ip, 4);
    slot->bytes = len;
    copy_bytes(slot->packet.data, data, len);
    socket->rx_tail = (u16)((socket->rx_tail + 1u) % UDP_RX_RING);
    socket->rx_count++;
}

static void receive_udp(const u8 *ip, u32 len)
{
    const u8 *udp = ip + IPV4_HEADER;
    u16 ip_len, udp_len;

    if (len < UDP_WIRE_SIZE || ip[0] != 0x45 || ip[9] != 17 ||
        (get16(ip + 6) & 0xbfffu) ||
        !equal_bytes(ip + 12, peer_ip, 4) ||
        !equal_bytes(ip + 16, self_ip, 4) || checksum(ip, IPV4_HEADER, 0))
        return;
    ip_len = get16(ip + 2);
    udp_len = get16(udp + 4);
    if (ip_len > len || udp_len < UDP_HEADER ||
        ip_len != IPV4_HEADER + udp_len ||
        udp_len > UDP_HEADER + RT_FD_DATA ||
        (get16(udp + 6) && checksum(udp, udp_len, udp_seed(ip, udp_len))))
        return;
    if (!get16(udp + 2))
        return;
    enqueue_rx(socket_at_port(get16(udp + 2)), peer_ip, get16(udp),
               udp + UDP_HEADER, (u16)(udp_len - UDP_HEADER));
}

static void net_poll(void)
{
    u16 pending;

    if (!net_up)
        return;
    pending = (u16)(rx.used.idx - rx_used);

    if (pending > VRING_NUM)
        return;
    __asm__ volatile("dmb ishld" ::: "memory");
    while (pending--) {
        const u32 slot = rx_used++ & VRING_MASK;
        const u32 index = rx.used.e[slot].id;
        const u32 len = rx.used.e[slot].len;

        if (index >= VRING_NUM)
            continue;
        const u8 *frame = rx_buffer[index] + NET_HEADER;

        if (len >= NET_HEADER + ETH_HEADER && len <= sizeof(rx_buffer[index]) &&
            equal_bytes(frame + 6, peer_mac, 6)) {
            if (get16(frame + 12) == 0x0806)
                arp_reply(frame + ETH_HEADER, len - NET_HEADER - ETH_HEADER);
            else if (get16(frame + 12) == 0x0800 &&
                     equal_bytes(frame, self_mac, 6))
                receive_udp(frame + ETH_HEADER, len - NET_HEADER - ETH_HEADER);
        }
        rx.avail.ring[rx.avail.idx & VRING_MASK] = (u16)index;
        __asm__ volatile("dmb ish" ::: "memory");
        rx.avail.idx++;
    }
}

static long send_udp(u16 src, u16 dst, const char *data, u32 len)
{
    u8 frame[ETH_HEADER + UDP_WIRE_SIZE + RT_FD_DATA];
    u8 *ip = frame + ETH_HEADER;
    u8 *udp = ip + IPV4_HEADER;
    u16 udp_len = (u16)(UDP_HEADER + len);
    u16 check;

    ethernet(frame, 0x0800);
    fd_zero(ip, IPV4_HEADER + UDP_HEADER);
    ip[0] = 0x45;
    put16(ip + 2, IPV4_HEADER + udp_len);
    put16(ip + 6, 0x4000); /* No fragmentation on this link. */
    ip[8] = 64;
    ip[9] = 17;
    copy_bytes(ip + 12, self_ip, 4);
    copy_bytes(ip + 16, peer_ip, 4);
    put16(ip + 10, checksum(ip, IPV4_HEADER, 0));
    put16(udp, src);
    put16(udp + 2, dst);
    put16(udp + 4, udp_len);
    copy_bytes(udp + UDP_HEADER, data, len);
    check = checksum(udp, udp_len, udp_seed(ip, udp_len));
    put16(udp + 6, check ? check : 0xffffu);
    int ret = net_send(frame, ETH_HEADER + IPV4_HEADER + udp_len);

    return ret < 0 ? ret : (long)len;
}

static u32 socket_count(void)
{
    u32 n = 0;

    for (u32 i = 0; i < UDP_SOCKETS; ++i)
        n += sockets[i].refs != 0;
    return n;
}

static int socket_open(void)
{
    for (u32 i = 0; i < UDP_SOCKETS; ++i) {
        if (!sockets[i].refs) {
            if (!socket_count())
                net_up = (net_open() == 0);
            fd_zero(&sockets[i], sizeof(sockets[i]));
            sockets[i].refs = 1;
            return RT_UDP_OCB + (int)i;
        }
    }
    return -ES_ENOMEM;
}

static bool bind_port(struct udp_socket *socket, u16 port)
{
    if (!port) {
        port = 49152;
        while (socket_at_port(port))
            ++port;
    } else if (socket_at_port(port)) {
        return false;
    }
    socket->port = port;
    return true;
}

long rt_udp_request(const struct rt_fdreq *req, struct rt_udp_packet *reply)
{
    u32 idx = req->ocb - RT_UDP_OCB;
    struct udp_socket *socket;
    u32 bytes;

    if (req->op == RT_FDOP_UDP_OPEN)
        return socket_open();
    if (idx >= UDP_SOCKETS || !sockets[idx].refs)
        return -ES_EBADF;
    socket = &sockets[idx];
    switch (req->op) {
    case RT_FDOP_BIND:
        if (socket->port)
            return -ES_EINVAL;
        return bind_port(socket, (u16)req->a) ? 0 : -98; /* EADDRINUSE */
    case RT_FDOP_UDP_SEND: {
        u16 dst_port = (u16)(req->rsv & 0xffffu);
        bool local = (req->rsv & RT_UDP_SEND_LOCAL) != 0u;

        if (!dst_port || req->a > RT_FD_DATA)
            return -ES_EINVAL;
        if (!socket->port)
            bind_port(socket, 0);
        if (local) {
            net_poll();
            enqueue_rx(socket_at_port(dst_port), self_ip, socket->port,
                       (const u8 *)req->data, (u16)req->a);
            return (long)req->a;
        }
        if (!net_up) {
            int ret = net_open();

            if (ret < 0)
                return ret;
            net_up = true;
        }
        return send_udp(socket->port, dst_port, req->data, req->a);
    }
    case RT_FDOP_UDP_RECV: {
        struct udp_rx_slot *slot;

        net_poll();
        if (!socket->rx_count)
            return UDP_NO_RX;
        slot = &socket->rx_ring[socket->rx_head];
        bytes = req->a < slot->bytes ? req->a : slot->bytes;
        *reply = slot->packet;
        socket->rx_head = (u16)((socket->rx_head + 1u) % UDP_RX_RING);
        socket->rx_count--;
        return bytes;
    }
    case RT_FDOP_POLL:
        net_poll();
        return socket->rx_count ? 1 : 0;
    case RT_FDOP_DUP:
        socket->refs++;
        return 0;
    case RT_FDOP_CLOSE:
        if (--socket->refs == 0 && !socket_count() && net_up) {
            net_write(VR_STATUS, 0);
            net_up = false;
        }
        return 0;
    default:
        return -95; /* EOPNOTSUPP */
    }
}
