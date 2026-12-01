/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Ported from PodBox's firmware/usbstack/usb_iap2.c (GPLv2+). Packet layout
 * from lvalen91/carplayd (public domain), pi/iap2_pi.c; PodBox's
 * docs/podbox/iap2-sources.md gives the source of every fact.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/

/* iAP2 over the iAP configuration's HID interface, with the iPod in an
 * iPhone's place: the transport and the link layer. The control session's
 * messages are control.c's. A car asks whether the device speaks iAP2 by
 * sending the probe below, which is also a well-formed iAP1 packet that
 * libiap refuses as an opening. The probe is echoed as an iPhone does, and
 * every report after it comes here instead of to libiap, until the next
 * connection. On the worker (iap2.h).
 *
 * - Sending: one packet at a time, split into the smallest input reports
 *   that hold it. The echo and the SYN+ACK are flags, built when the
 *   endpoint is free; the iPod's data packets wait in a ring of slots until
 *   acknowledged, and each carries the acknowledgement of the last packet
 *   taken from the car. A bare acknowledgement goes only to a car whose SYN
 *   asks for one in time (see cack).
 * - The link layer: packets start FF 5A, with a 9-byte header (length,
 *   control bits, sequence, acknowledgement, session, header checksum) and
 *   a checksummed payload. The car opens with a SYN carrying its link
 *   parameters; the iPod answers SYN+ACK with the same parameters, the
 *   packet length capped at what it can take and, to a car that
 *   retransmits, a window of 0x7F, as an iPhone does. Once the car
 *   acknowledges that, the link is up.
 * - Receiving: reports reassembled into packets, and the control session's
 *   packets into messages. */

#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"

#include "iap2.h"

static const uint8_t probe[] = {0xFF, 0x55, 0x02, 0x00, 0xEE, 0x10};

#define SOP1       0xFF
#define SOP2       0x5A
#define CTL_SYN    0x80
#define CTL_ACK    0x40
#define CTL_EAK    0x20
#define CTL_RST    0x10
#define HEADER_LEN 9
#define SYN_FIXED  10   /* link parameters ahead of the session list */

/* an iAP HID report: its ID, then the link control byte */
#define LC_CONTINUE      0x01
#define LC_MORE_TO_FOLLOW 0x02

static bool seen;           /* the probe has been answered */

/* The probe and its echo in the log as Standard's libiap logs the probe and
 * its answer, an iAP1 packet from its lingo on: 00 EE */
static void log_probe(bool out)
{
    iap2_log_packet(out, probe + 3, 2);
}

/* ---- link state --------------------------------------------------------- */

static bool synced;         /* the car's SYN has been answered */
static bool link_up;        /* ... and the answer acknowledged */
static uint8_t my_seq;      /* the iPod's last sequence number used */
static uint8_t syn_seq;     /* the SYN+ACK's */
static uint8_t peer_seq;    /* the car's, last packet taken in order */
static uint8_t syn_ack[48]; /* the SYN+ACK's payload */
static size_t syn_ack_len;
static uint8_t control_session;
static uint8_t file_session;      /* the file transfer session, or 0 */
static unsigned window;     /* the car's outstanding packets, capped */
static size_t peer_max;     /* the longest packet the car takes */
static uint8_t last_ack;    /* the car's latest acknowledgement */
static long rto;            /* retransmission timeout, ticks; 0 never */
static unsigned max_sends;  /* sends of one packet before giving up */
/* A bare ACK goes only to a car whose SYN gives a cumulative
 * acknowledgement timeout. Trap: one that gives 0 stops reading after a
 * bare ACK (PodBox's Mazda); one that gives a timeout (a Lexus) sends its
 * packets again until acknowledged, and an iPhone acknowledges them bare
 * when it has no reply. */
static long cack;           /* cumulative acknowledgement timeout, ticks */
static unsigned max_cacks;  /* its packets left unacknowledged at most */
static unsigned unacked;    /* its packets taken since the iPod last sent */
static long unacked_since;

static unsigned head, count; /* the ring: oldest unacknowledged, and how many */
static size_t cs_len;       /* control bytes waiting for a whole message */
static size_t rx_len;
/* A packet begun in a transfer that ended before it did: kept for the next
 * transfer, unless that opens a packet of its own */
static bool rx_partial;

enum
{
    SEND_ECHO    = 1 << 0,
    SEND_SYN_ACK = 1 << 1,
    SEND_ACK     = 1 << 2,
};
static unsigned pending;
static uint8_t ctl[HEADER_LEN + sizeof(syn_ack) + 1];
static const uint8_t *tx;
static size_t tx_len, tx_off;
static bool tx_busy;
static struct iap2_slot *tx_slot;   /* the data packet going out, or NULL */
static long tx_started;             /* when the report in flight was queued */
static bool tx_stuck_logged;

#define SLOT(i) (&lm->slots[(i) % IAP2_SLOTS])
static struct iap2_link_mem *lm;

/* ---- sending ------------------------------------------------------------ */

struct report_size
{
    uint8_t id;
    uint8_t size;   /* from the link control byte */
};

/* As usb_iap.c's report descriptors declare the input reports, up to the
 * largest that fits IAP2_REPORT_MAX */
static const struct report_size in_hs[] = {
    {0x01, 0x05}, {0x02, 0x09}, {0x03, 0x0D}, {0x04, 0x11},
    {0x05, 0x19}, {0x06, 0x31}, {0x07, 0x5F},
};
static const struct report_size in_fs[] = {
    {0x01, 0x0C}, {0x02, 0x0E}, {0x03, 0x14}, {0x04, 0x3F},
};

/* the smallest report holding n bytes, else the largest */
static const struct report_size *report_for(size_t n)
{
    const bool hs = iap2_port_highspeed();
    const struct report_size *t = hs ? in_hs : in_fs;
    const size_t num = hs ? ARRAYLEN(in_hs) : ARRAYLEN(in_fs);
    for (size_t i = 0; i < num; i++)
        if (t[i].size >= n + 1)
            return &t[i];
    return &t[num - 1];
}

static uint8_t checksum(const uint8_t *b, size_t n)
{
    uint8_t sum = 0;
    while (n--)
        sum += *b++;
    return -sum;
}

static void put_header(uint8_t *p, size_t len, uint8_t control, uint8_t seq,
                       uint8_t session)
{
    p[0] = SOP1;
    p[1] = SOP2;
    p[2] = len >> 8;
    p[3] = len;
    p[4] = control;
    p[5] = seq;
    p[6] = peer_seq;
    p[7] = session;
    p[8] = checksum(p, 8);
}

static void build_ctl(uint8_t control, const uint8_t *payload, size_t n)
{
    tx_len = HEADER_LEN + (n ? n + 1 : 0);
    put_header(ctl, tx_len, control, my_seq, 0);
    if (n)
    {
        memcpy(ctl + HEADER_LEN, payload, n);
        ctl[HEADER_LEN + n] = checksum(payload, n);
    }
    tx = ctl;
    iap2_log_packet(true, ctl, tx_len);
}

/* The first queued packet inside the car's window. With no retransmission
 * there is nothing to keep a packet for: it leaves the ring once sent, and
 * the window does not hold the next back (an iPhone has had 148 packets
 * unacknowledged by PodBox's Mazda at once). */
static struct iap2_slot *next_queued(void)
{
    const unsigned limit = rto ? MIN(count, window) : count;
    for (unsigned i = 0; i < limit; i++)
    {
        struct iap2_slot *s = SLOT(head + i);
        if (s->queued)
            return s;
    }
    return NULL;
}

static void send_next(void)
{
    struct iap2_slot *s;
    uint8_t *report = iap2_report_buf();
    if (tx_busy || !report)
        return;
    if (tx_off >= tx_len)
    {
        tx_off = 0;
        tx_len = 0;
        if (pending & SEND_ECHO)
        {
            pending &= ~SEND_ECHO;
            tx = probe;
            tx_len = sizeof(probe);
            log_probe(true);
        }
        else if (pending & SEND_SYN_ACK)
        {
            pending &= ~SEND_SYN_ACK;
            build_ctl(CTL_SYN | CTL_ACK, syn_ack, syn_ack_len);
        }
        else if (link_up && (s = next_queued()) != NULL)
        {
            /* it names the car's last packet, as a bare ACK would */
            pending &= ~SEND_ACK;
            unacked = 0;
            s->packet[6] = peer_seq;
            s->packet[8] = checksum(s->packet, 8);
            s->queued = false;
            s->tries++;
            s->sent = current_tick;
            tx = s->packet;
            tx_len = s->len;
            tx_slot = s;
            if (s->tries > 1)
                iap2_log("iap2 again seq %02x", s->packet[5]);
        }
        else if (link_up && (pending & SEND_ACK))
        {
            pending &= ~SEND_ACK;
            unacked = 0;
            build_ctl(CTL_ACK, NULL, 0);
        }
        else
            return;
    }

    const struct report_size *rs = report_for(tx_len - tx_off);
    const size_t take = MIN(rs->size - 1u, tx_len - tx_off);
    memset(report, 0, 1 + rs->size);
    report[0] = rs->id;
    report[1] = (tx_off ? LC_CONTINUE : 0) |
                (tx_off + take < tx_len ? LC_MORE_TO_FOLLOW : 0);
    memcpy(report + 2, tx + tx_off, take);
    tx_off += take;
    int ret = iap2_port_send(report, 1 + rs->size);
    if (ret == 0)
    {
        tx_busy = true;
        tx_started = current_tick;
    }
    else
    {
        iap2_log("iap2 send failed %d", ret);
        tx_len = tx_off = 0;
        if (tx_slot)
            tx_slot->queued = true;
        tx_slot = NULL;
    }
}

static void drop_acked(void);

/* The report in flight has gone, or failed: the driver doesn't say which,
 * and a packet is only sent again as the car's link parameters ask */
bool iap2_link_sent(void)
{
    if (!seen || !tx_busy)
        return false;
    tx_busy = false;
    tx_stuck_logged = false;
    if (tx_slot && tx_off >= tx_len)
    {
        /* never sent again, so done with once sent */
        if (!rto && count && tx_slot == SLOT(head))
        {
            head = (head + 1) % IAP2_SLOTS;
            count--;
        }
        tx_slot = NULL;
        if (rto)
            drop_acked();
    }
    send_next();
    if (link_up && count < IAP2_SLOTS)
        iap2_control_room();
    return true;
}

size_t iap2_room(void)
{
    return link_up ? IAP2_SLOTS - count : 0;
}

static uint8_t *packet_start(size_t *room, size_t longest)
{
    if (!link_up || count == IAP2_SLOTS || !lm)
        return NULL;
    *room = MIN(peer_max, longest) - HEADER_LEN - 1;
    return SLOT(head + count)->packet + HEADER_LEN;
}

uint8_t *iap2_message_start(size_t *room)
{
    return packet_start(room, IAP2_CONTROL_PACKET);
}

/* At full speed no longer than a control message: a piece goes in 62-byte
 * reports, one a frame, and 4 KB would take long enough to come near the
 * shortest retransmission timeout the iPod takes of a car (100 ms, as
 * take_syn() floors it) before its last report */
uint8_t *iap2_file_start(size_t *room)
{
    return packet_start(room, iap2_port_highspeed() ? IAP2_MAX_PACKET
                                                    : IAP2_CONTROL_PACKET);
}

static void message_send(size_t n, uint8_t session)
{
    struct iap2_slot *s = SLOT(head + count);
    s->len = HEADER_LEN + n + 1;
    put_header(s->packet, s->len, CTL_ACK, ++my_seq, session);
    s->packet[HEADER_LEN + n] = checksum(s->packet + HEADER_LEN, n);
    s->queued = true;
    s->tries = 0;
    count++;
    send_next();
}

void iap2_message_send(size_t n)
{
    message_send(n, control_session);
}

bool iap2_file_send(size_t n)
{
    if (!file_session)
        return false;
    message_send(n, file_session);
    return true;
}

/* ---- the link layer ----------------------------------------------------- */

static void reset_link(void)
{
    synced = false;
    link_up = false;
    count = 0;
    tx_slot = NULL;
    last_ack = my_seq;
    cs_len = 0;
    unacked = 0;
    pending &= ~(SEND_SYN_ACK | SEND_ACK);
    iap2_control_reset();
}

/* Retransmitted SYNs get the same answer. */
static void take_syn(uint8_t seq, const uint8_t *payload, size_t n)
{
    if (n < SYN_FIXED || n > sizeof(syn_ack) || payload[0] != 1)
        return;
    memcpy(syn_ack, payload, n);
    syn_ack_len = n;
    peer_max = MIN(MAX((size_t)(payload[2] << 8 | payload[3]),
                       (size_t)HEADER_LEN + 2), (size_t)IAP2_MAX_PACKET);
    if ((syn_ack[2] << 8 | syn_ack[3]) > IAP2_RX_PACKET)
    {
        syn_ack[2] = IAP2_RX_PACKET >> 8;
        syn_ack[3] = IAP2_RX_PACKET & 0xff;
    }
    /* The iPod holds nothing it receives, so takes any number of packets
     * unacknowledged; an iPhone offers 0x7F to a car that retransmits and
     * echoes the window to one that does not. */
    if (payload[8])
        syn_ack[1] = 0x7F;
    window = MAX(1, MIN(payload[1], IAP2_SLOTS));
    /* The car's retransmission timeout and retransmissions, as it gives
     * them. Trap: PodBox's Mazda gives 0 for both and leaves packets
     * unacknowledged for seconds; an iPhone never sends one again, and a
     * packet sent again stops that car reading. */
    max_sends = payload[8] + 1u;
    rto = payload[8] ? (payload[4] << 8 | payload[5]) * HZ / 1000 : 0;
    if (rto && rto < HZ / 10)
        rto = HZ / 10;
    cack = (payload[6] << 8 | payload[7]) * HZ / 1000;
    if (!cack && (payload[6] | payload[7]))
        cack = 1;
    max_cacks = payload[9];
    unacked = 0;
    control_session = 0;
    file_session = 0;
    for (size_t i = SYN_FIXED; i + 3 <= n; i += 3)
    {
        if (payload[i + 1] == 0)
            control_session = payload[i];
        else if (payload[i + 1] == 1)
            file_session = payload[i];
    }
    syn_seq = my_seq;
    peer_seq = seq;
    synced = true;
    pending |= SEND_SYN_ACK;
    iap2_log("iap2 syn max %u rto %u cack %u retries %u sessions %u/%u",
             (unsigned)(payload[2] << 8 | payload[3]),
             (unsigned)(payload[4] << 8 | payload[5]),
             (unsigned)(payload[6] << 8 | payload[7]), payload[8],
             control_session, file_session);
}

/* Everything the car has acknowledged leaves the ring, except the packet
 * still going out: the endpoint reads it until iap2_link_sent(). */
static void drop_acked(void)
{
    while (count)
    {
        struct iap2_slot *s = SLOT(head);
        if (!s->tries || s == tx_slot
            || (uint8_t)(last_ack - s->packet[5]) >= 128)
            break;
        head = (head + 1) % IAP2_SLOTS;
        count--;
    }
}

static void take_ack(uint8_t ack)
{
    if (!link_up && ack == syn_seq)
    {
        link_up = true;
        iap2_log("iap2 link up, window %u", window);
        iap2_control_link_up();
    }
    last_ack = ack;
    drop_acked();
}

/* Whole messages off the front of the control session's bytes. */
static void take_control(const uint8_t *data, size_t n)
{
    uint8_t *cs = lm->cs;
    if (cs_len + n > sizeof(lm->cs))
        cs_len = 0;
    memcpy(cs + cs_len, data, n);
    cs_len += n;
    size_t off = 0;
    while (cs_len - off >= 6)
    {
        const uint8_t *m = cs + off;
        const size_t len = m[2] << 8 | m[3];
        if (m[0] != 0x40 || m[1] != 0x40 || len < 6 || len > sizeof(lm->cs))
        {
            off = cs_len;
            break;
        }
        if (cs_len - off < len)
            break;
        iap2_control_receive(m, len);
        off += len;
    }
    memmove(cs, cs + off, cs_len - off);
    cs_len -= off;
}

static void take_packet(const uint8_t *p, size_t len)
{
    const uint8_t control = p[4], seq = p[5], session = p[7];
    const uint8_t *payload = p + HEADER_LEN;
    const size_t n = len > HEADER_LEN ? len - HEADER_LEN - 1 : 0;
    if (n && checksum(payload, n + 1) != 0)
    {
        iap2_log("iap2 bad checksum, seq %02x", seq);
        return;
    }
    /* the file session's are covers and lists the car acknowledges */
    if (!file_session || session != file_session)
        iap2_log_packet(false, p, len);

    if (control & CTL_RST)
    {
        iap2_log("iap2 reset by the car");
        reset_link();
        return;
    }
    if (control & CTL_SYN)
    {
        if (link_up)
            reset_link();
        take_syn(seq, payload, n);
        return;
    }
    if (!synced)
        return;
    if (control & CTL_ACK)
        take_ack(p[6]);
    if (control & CTL_EAK)
    {
        for (size_t i = 0; i < n; i++)
            for (unsigned j = 0; j < count; j++)
            {
                struct iap2_slot *s = SLOT(head + j);
                if (s->tries && s->packet[5] == payload[i])
                    s->queued = true;
            }
    }
    else if (n)
    {
        /* Out of order or repeated, the packet is dropped; the iPod's next
         * packet names the last one taken, and a car that retransmits sends
         * the missing one again. One repeated, its acknowledgement lost, is
         * acknowledged again. One before the link is up is not taken, so
         * not acknowledged either. A car that never retransmits (no
         * retries in its SYN) can't fill a gap: a packet ahead of the next
         * one, after one corrupted or lost on the way, is taken as the
         * next, the gap noted, or every later one would be dropped too. A
         * message cut by the gap is dropped with it. */
        const uint8_t ahead = (uint8_t)(seq - peer_seq - 1);
        const bool gap = ahead != 0 && ahead < 127 && max_sends <= 1;
        if (link_up && gap)
        {
            iap2_log("iap2 %u packets lost before seq %02x",
                     (unsigned)ahead, seq);
            cs_len = 0;
        }
        if (link_up && (ahead == 0 || gap))
        {
            peer_seq = seq;
            if (cack && !unacked++)
                unacked_since = current_tick;
            if (cack && max_cacks && unacked >= max_cacks)
                pending |= SEND_ACK;
            if (session == control_session)
                take_control(payload, n);
            else if (file_session && session == file_session)
                iap2_control_file(payload, n);
        }
        else if (link_up && cack && (uint8_t)(peer_seq - seq) < 128)
            pending |= SEND_ACK;
    }
}

/* ---- receiving ---------------------------------------------------------- */

static bool opens_packet(const uint8_t *p, size_t n)
{
    return n >= HEADER_LEN && p[0] == SOP1 && p[1] == SOP2 &&
           checksum(p, HEADER_LEN) == 0;
}

/* Whole packets off the front of rx. What is left of the last report of a
 * transfer is padding, which goes, or a packet the car finishes in its
 * next transfer without marking it continued. */
static void take_packets(bool last)
{
    uint8_t *rx = lm->rx;
    size_t off = 0;
    bool waiting = false;
    while (rx_len - off >= HEADER_LEN)
    {
        const uint8_t *p = rx + off;
        if (p[0] != SOP1 || p[1] != SOP2 || checksum(p, HEADER_LEN) != 0)
        {
            off++;
            continue;
        }
        const size_t len = p[2] << 8 | p[3];
        if (len < HEADER_LEN)
        {
            off++;
            continue;
        }
        if (len > IAP2_RX_PACKET)
        {
            iap2_log("iap2 packet too long: %u", (unsigned)len);
            off = rx_len;
            break;
        }
        if (rx_len - off < len)
        {
            waiting = true;
            break;
        }
        take_packet(p, len);
        /* the car may have reset the link meanwhile: rx is still whole */
        off += len;
    }
    rx_partial = last && waiting;
    if (last && !waiting)
        rx_len = 0;
    else
    {
        memmove(rx, rx + off, rx_len - off);
        rx_len -= off;
    }
}

/* From the tick and on each report, so a bare ACK is late by a tick at most */
static void check_ack_due(void)
{
    if (unacked && !TIME_BEFORE(current_tick, unacked_since + cack))
        pending |= SEND_ACK;
}

bool iap2_link_seen(void)
{
    return seen;
}

/* r: the output report as SET_REPORT brought it, its ID first */
bool iap2_link_report(const uint8_t *r, size_t len)
{
    lm = iap2_link_mem();
    if (!lm || len < 2)
        return false;
    const uint8_t link_control = r[1];
    const uint8_t *data = r + 2;
    size_t n = len - 2;
    const bool first = !(link_control & LC_CONTINUE);
    const bool is_probe = first && n >= sizeof(probe) &&
                          !memcmp(data, probe, sizeof(probe));
    if (!is_probe && !seen)
        return false;

    if (is_probe)
    {
        log_probe(false);
        if (!seen)
            iap2_log("iap2 probe answered");
        seen = true;
        reset_link();
        rx_len = 0;
        rx_partial = false;
        pending |= SEND_ECHO;
    }
    else
    {
        if (first && !(rx_partial && !opens_packet(data, n)))
            rx_len = 0;
        rx_partial = false;
        n = MIN(n, sizeof(lm->rx) - rx_len);
        memcpy(lm->rx + rx_len, data, n);
        rx_len += n;
        take_packets(!(link_control & LC_MORE_TO_FOLLOW));
    }
    check_ack_due();
    send_next();
    return true;
}

bool iap2_link_tick(void)
{
    if (!seen)
        return false;
    lm = iap2_link_mem();
    if (!lm)
        return true;
    if (link_up && count && rto)
    {
        struct iap2_slot *s = SLOT(head);
        if (s->tries && !s->queued && TIME_AFTER(current_tick, s->sent + rto))
        {
            if (s->tries >= max_sends)
            {
                iap2_log("iap2 link lost: seq %02x sent %u times",
                         s->packet[5], s->tries);
                reset_link();
            }
            else
                s->queued = true;
        }
    }
    check_ack_due();
    if (tx_busy && !tx_stuck_logged &&
        TIME_AFTER(current_tick, tx_started + HZ))
    {
        /* the car has stopped collecting the interrupt endpoint, or the
         * controller has lost the transfer */
        iap2_log("iap2 report not taken for a second");
        tx_stuck_logged = true;
    }
    if (link_up)
        iap2_control_tick();
    send_next();
    return true;
}

void iap2_link_connect(void)
{
    seen = false;
    my_seq = 1;
    peer_seq = 0;
    head = 0;
    pending = 0;
    tx_len = tx_off = 0;
    tx_busy = false;
    tx_slot = NULL;
    tx_stuck_logged = false;
    rx_len = 0;
    rx_partial = false;
    lm = iap2_link_mem();
    reset_link();
}
