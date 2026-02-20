#define _GNU_SOURCE
#include "lldp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <arpa/inet.h>
#include <net/ethernet.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

/* LLDP ethertype */
#define LLDP_ETHERTYPE 0x88cc
#define RX_BUFFER_SIZE 2048

#include <pthread.h>
#include <signal.h>

static char cur_switch[64] = "UNKNOWN";
static char cur_port[64] = "--";

static int lldp_sock = -1;
static int lldp_ifindex = 0;
static char lldp_iface[IFNAMSIZ] = "eth0";

static void parse_lldp_tlvs(const unsigned char *data, int size)
{
    int offset = 0;

    while (offset + 2 <= size) {
        uint16_t tlv_header = ((uint16_t)data[offset] << 8) | data[offset + 1];
        offset += 2;

        int type = (tlv_header >> 9) & 0x7F;
        int length = tlv_header & 0x1FF;

        if (type == 0) break; /* End of LLDPDU */

        if (length < 0 || offset + length > size) break;

        if (type == 5) { /* System Name */
            /* store without the "Switch: " prefix here; getter formats it */
            int copylen = (length < (int)sizeof(cur_switch) - 1) ? length : (int)sizeof(cur_switch) - 1;
            if (copylen > 0) {
                memcpy(cur_switch, &data[offset], copylen);
                cur_switch[copylen] = '\0';
            }
        } else if (type == 2) { /* Port ID */
            /* Port ID TLV: first byte is subtype, remaining is identifier */
            if (length >= 1) {
                int idlen = length - 1;
                int copylen = (idlen < (int)sizeof(cur_port) - 1) ? idlen : (int)sizeof(cur_port) - 1;
                if (copylen > 0) {
                    memcpy(cur_port, &data[offset + 1], copylen);
                    cur_port[copylen] = '\0';
                }
            }
        }

        offset += length;
    }
}

void lldp_init(void)
{
    /* initialize display defaults */
    snprintf(cur_switch, sizeof(cur_switch), "UNKNOWN");
    snprintf(cur_port, sizeof(cur_port), "--");

    lldp_sock = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (lldp_sock < 0) {
        /* leave socket -1; poll function will simply no-op */
        lldp_sock = -1;
        return;
    }

    lldp_ifindex = if_nametoindex(lldp_iface);
    if (lldp_ifindex == 0) {
        close(lldp_sock);
        lldp_sock = -1;
        return;
    }

    struct sockaddr_ll sll;
    memset(&sll, 0, sizeof(sll));
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ALL);
    sll.sll_ifindex = lldp_ifindex;

    if (bind(lldp_sock, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
        close(lldp_sock);
        lldp_sock = -1;
        return;
    }

    struct packet_mreq mreq = {0};
    mreq.mr_ifindex = lldp_ifindex;
    mreq.mr_type    = PACKET_MR_PROMISC;

    if (setsockopt(lldp_sock, SOL_PACKET, PACKET_ADD_MEMBERSHIP,
                    &mreq, sizeof(mreq)) == -1) {
        perror("setsockopt PACKET_ADD_MEMBERSHIP promisc");
    }
}

/* Background thread control */
static volatile sig_atomic_t lldp_running = 0;
static pthread_t lldp_thread;
static int lldp_poll_interval_ms = 50; /* polling interval in ms */

static void *lldp_thread_fn(void *arg)
{
    /* initialize and then poll in a loop */
    lldp_init();

    while (lldp_running) {
        lldp_poll_update();
        if (!lldp_running) break;
        usleep((useconds_t)lldp_poll_interval_ms * 1000);
    }

    return NULL;
}

int lldp_start(void)
{
    if (lldp_running) return 0; /* already running */
    lldp_running = 1;
    if (pthread_create(&lldp_thread, NULL, lldp_thread_fn, NULL) != 0) {
        lldp_running = 0;
        return -1;
    }
    /* Detached style: we won't join this thread */
    pthread_detach(lldp_thread);
    return 0;
}

void lldp_stop(void)
{
    lldp_running = 0;
    if (lldp_sock >= 0) {
        close(lldp_sock);
        lldp_sock = -1;
    }
}

int lldp_poll_update(void)
{
    if (lldp_sock < 0) return 0;

    unsigned char buf[RX_BUFFER_SIZE];
    ssize_t len = recv(lldp_sock, buf, sizeof(buf), 0);

    if (len < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        return 0;
    }

    if ((size_t)len < sizeof(struct ethhdr)) return 0;

    struct ethhdr *eth = (struct ethhdr *)buf;
    if (ntohs(eth->h_proto) != LLDP_ETHERTYPE) return 0;

    const unsigned char *payload = buf + sizeof(struct ethhdr);
    int payload_len = (int)len - (int)sizeof(struct ethhdr);
    if (payload_len <= 0) return 0;

    parse_lldp_tlvs(payload, payload_len);
    return 0;
}

int lldp_get_switch(char *dst, size_t len)
{
    if (!dst || len == 0) return -1;
    snprintf(dst, len, "Switch: %s", cur_switch);
    return 0;
}

int lldp_get_port(char *dst, size_t len)
{
    if (!dst || len == 0) return -1;
    snprintf(dst, len, "Port %s", cur_port);
    return 0;
}
