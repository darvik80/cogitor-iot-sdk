#ifndef LWIP_PORT_LWIPOPTS_H
#define LWIP_PORT_LWIPOPTS_H

/**
 * @file lwipopts.h
 * @brief lwIP 2.2 for the STM32H743 netbridge example: sockets, tcpip thread,
 * static pools.
 *
 * NO_SYS=0 is what the SDK port assumes: cogitor::hal::stm32::TcpStream and the
 * listener in net/ are built on lwip_socket(), and netbridge registers its netif
 * through the tcpip thread. Every buffer is a static pool (MEMP_MEM_MALLOC=0) so
 * the stack cannot fail because a TLS handshake happened to eat the heap, and the
 * pools are placed in DTCM by the linker script.
 */

#define NO_SYS                      0
#define SYS_LIGHTWEIGHT_PROT        1
#define LWIP_TIMERS                 1
#define LWIP_TIMERS_CUSTOM          0
#define LWIP_EVENT_API              0
#define LWIP_CALLBACK_API           1

#define LWIP_SOCKET                 1
#define LWIP_NETCONN                1
#define LWIP_COMPAT_SOCKETS         0
#define LWIP_SO_RCVTIMEO            1
#define LWIP_SO_SNDTIMEO            1
#define LWIP_SO_RCVBUF              1
#define LWIP_ALTCP                  0
#define LWIP_NETIF_API              0
#define LWIP_NETIF_LOOPBACK         0
#define LWIP_HAVE_LOOPIF            0

#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_ARP                    1
#define LWIP_ETHERNET               1
#define LWIP_ICMP                   1
#define LWIP_UDP                    1
#define LWIP_TCP                    1
#define LWIP_RAW                    0
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    0
#define LWIP_DNS                    1
#define LWIP_IGMP                   0
#define LWIP_AUTOIP                 0
#define LWIP_ACD                    0
#define IP_REASSEMBLY               0
#define IP_FRAG                     0
#define LWIP_MULTICAST_PING         1
#define LWIP_BROADCAST_PING         1

#define LWIP_NETIF_TX_SINGLE_PBUF   1
#define LWIP_NETIF_STATUS_CALLBACK  1
#define LWIP_NETIF_LINK_CALLBACK    1
#define ETH_PAD_SIZE                0
#define ARP_TABLE_SIZE              8
#define ARP_QUEUEING                1
#define DHCP_DOES_ARP_CHECK         0
#define DNS_TABLE_SIZE              4
#define DNS_MAX_NAME_LENGTH         128
#define DNS_MAX_SERVERS             2

/* 8 segments in each direction covers one full-MTU MQTT publish plus the HTTP
 * response that is usually in flight when the browser reloads. */
#define TCP_MSS                     1460
#define TCP_WND                     (8 * TCP_MSS)
#define TCP_SND_BUF                 (8 * TCP_MSS)
#define TCP_SND_QUEUELEN            40
#define TCP_OVERSIZE                TCP_MSS
#define TCP_LISTEN_BACKLOG          1
#define TCP_DEFAULT_LISTEN_BACKLOG  2
#define TCP_KEEPIDLE_DEFAULT        60000UL
#define TCP_KEEPINTVL_DEFAULT       15000UL
#define TCP_KEEPCNT_DEFAULT         4U
#define MEMP_NUM_TCP_PCB            12

/* Two listeners is the steady state (HTTP plus whatever the platform side needs),
 * but a browser opening a second tab while the first is being served transiently
 * needs more; the extra two cost 2 * MEMP_TAB slots, not RAM per connection. */
#define MEMP_NUM_TCP_PCB_LISTEN     4
#define MEMP_NUM_TCP_SEG            48

#define MEMP_NUM_UDP_PCB            6
#define MEMP_NUM_ARP_QUEUE          8
#define MEMP_NUM_NETBUF             12
#define MEMP_NUM_NETCONN            12
#define MEMP_NUM_SYS_TIMEOUT        8

#define MEM_ALIGNMENT               4
#define MEM_SIZE                    (32 * 1024)
#define MEMP_MEM_MALLOC             0
#define MEMP_OVERFLOW_CHECK         0
#define PBUF_POOL_SIZE              24
#define PBUF_POOL_BUFSIZE           1540
#define PBUF_LINK_HLEN              14
#define PBUF_LINK_ENCAPSULATION_HLEN 0

/* Thread shapes, read by lwIP's tcpip.c through sys_arch.c's sys_thread_new().
 * The tcpip thread runs above the application task so a slow web handler cannot
 * stall retransmission timers. */
#define TCPIP_THREAD_NAME           "tcpip"
#define TCPIP_THREAD_STACKSIZE      1024u
#define TCPIP_THREAD_PRIO           6u
#define TCPIP_MBOX_SIZE             16u
#define DEFAULT_THREAD_STACKSIZE    512u
#define DEFAULT_RAW_RECVMBOX_SIZE   8u
#define DEFAULT_UDP_RECVMBOX_SIZE   8u
#define DEFAULT_TCP_RECVMBOX_SIZE   12u
#define DEFAULT_ACCEPTMBOX_SIZE     6u

#define LWIP_STATS                  0
#define LWIP_DEBUG                  0
#define LWIP_NOASSERT               0

/* arch/cc.h declares these over the on-chip RNG and the console. */
#define LWIP_RAND()                 lwip_port_rand()
#define LWIP_PLATFORM_ASSERT(x)     lwip_port_panic(x)
#define LWIP_PLATFORM_DIAG(x)       do { } while (0)

#endif /* LWIP_PORT_LWIPOPTS_H */
