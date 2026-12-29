// SPDX-License-Identifier: GPL-2.0-only
/*
 * f6600p-omcid - Minimal opt-in ITU-T G.988 baseline OMCI responder for
 * ZTE ZXHN F6600P (ZX279128S native GPON driver).
 *
 * Binds AF_PACKET/SOCK_RAW to the "omci" netdev, answers baseline 48-byte
 * OMCI requests from the OLT, and programs active T-CONT / GEM Port-IDs
 * into /sys/devices/platform/soc/920c0000.pon/{tcont,gem_port}.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define GPON_SYSFS	"/sys/devices/platform/soc/920c0000.pon"
#define OMCI_DEV	"omci"
#define OMCI_FRAME_LEN	48

/* G.988 Message Types (low 5 bits) */
#define OMCI_CREATE		4
#define OMCI_DELETE		6
#define OMCI_SET		8
#define OMCI_GET		9
#define OMCI_MIB_UPLOAD		13
#define OMCI_MIB_UPLOAD_NEXT	14
#define OMCI_MIB_RESET		15
#define OMCI_REBOOT		25
#define OMCI_GET_NEXT		26

/* G.988 Managed Entity Classes */
#define ME_ONU_DATA		2
#define ME_CARDHOLDER		5
#define ME_CIRCUIT_PACK		6
#define ME_SW_IMAGE		7
#define ME_PPTP_ETH_UNI		11
#define ME_ONU_G		256
#define ME_ONU2_G		257
#define ME_TCONT		262
#define ME_ANI_G		263
#define ME_UNI_G		264
#define ME_GEM_IWTP		266
#define ME_GEM_PORT_CTP		268
#define ME_PRIORITY_QUEUE	277
#define ME_VEIP			329

static volatile sig_atomic_t g_running = 1;
static int g_verbose = 1;
static int g_led_ctrl = 0;
static int g_tx_len = OMCI_FRAME_LEN;
static int g_last_led_mode = -1; /* 0=LOS/O1, 1=ranging O2-O4, 2=O5 */
static uint8_t g_mib_sync = 0;
static int g_gem_cnt = 0;
static int g_hgu_mode = 0;       /* 0=SFU (ME 11 PPTP ETH UNI), 1=HGU (ME 329 VEIP) */
static int g_allow_reboot = 0;   /* 0=ignore OMCI_REBOOT, 1=ACK and reboot */
static char g_hw_ver[15] = "V9.1.10";
static char g_equip_id[21] = "F6600P";
static char g_sw_ver0[15] = "V9.1.10";
static char g_sw_ver1[15] = "V9.1.10";

static void write_file_str(const char *path, const char *val)
{
	FILE *fp = fopen(path, "w");
	if (fp) {
		fputs(val, fp);
		fclose(fp);
	}
}

static void update_leds_from_state(void)
{
	char st[16] = { 0 };
	FILE *fp;
	int mode;

	fp = fopen(GPON_SYSFS "/state", "r");
	if (!fp)
		return;
	if (!fgets(st, sizeof(st), fp))
		st[0] = '\0';
	fclose(fp);

	if (strncmp(st, "O5", 2) == 0)
		mode = 2;
	else if (strncmp(st, "O2", 2) == 0 || strncmp(st, "O3", 2) == 0 || strncmp(st, "O4", 2) == 0)
		mode = 1;
	else
		mode = 0;

	if (mode == g_last_led_mode)
		return;
	g_last_led_mode = mode;

	/* On any drop out of O5 (O1/LOS or O2 deactivation), invalidate MIB sync so OLT re-provisions */
	if (mode != 2) {
		g_mib_sync = 0;
		g_gem_cnt = 0;
	}

	if (!g_led_ctrl)
		return;

	if (mode == 2) {
		write_file_str("/sys/class/leds/f6600p:green:pon/trigger", "none");
		write_file_str("/sys/class/leds/f6600p:green:pon/brightness", "255");
		write_file_str("/sys/class/leds/f6600p:red:los/trigger", "none");
		write_file_str("/sys/class/leds/f6600p:red:los/brightness", "0");
	} else if (mode == 1) {
		write_file_str("/sys/class/leds/f6600p:green:pon/trigger", "timer");
		write_file_str("/sys/class/leds/f6600p:green:pon/delay_on", "250");
		write_file_str("/sys/class/leds/f6600p:green:pon/delay_off", "250");
		write_file_str("/sys/class/leds/f6600p:red:los/trigger", "none");
		write_file_str("/sys/class/leds/f6600p:red:los/brightness", "0");
	} else {
		write_file_str("/sys/class/leds/f6600p:green:pon/trigger", "none");
		write_file_str("/sys/class/leds/f6600p:green:pon/brightness", "0");
		write_file_str("/sys/class/leds/f6600p:red:los/trigger", "timer");
		write_file_str("/sys/class/leds/f6600p:red:los/delay_on", "500");
		write_file_str("/sys/class/leds/f6600p:red:los/delay_off", "500");
	}
}
static uint8_t g_serial[8] = { 'Z', 'T', 'E', 'G', 0xdd, 0x21, 0xc5, 0x87 };

struct gem_entry {
	uint16_t inst;
	uint16_t port_id;
};

static struct gem_entry g_gems[32];

static void on_signal(int sig)
{
	(void)sig;
	g_running = 0;
}

static uint32_t omci_crc32(const uint8_t *buf, size_t len)
{
	uint32_t crc = 0xffffffffu;
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= (uint32_t)buf[i] << 24;
		for (b = 0; b < 8; b++) {
			if (crc & 0x80000000u)
				crc = (crc << 1) ^ 0x04c11db7u;
			else
				crc <<= 1;
		}
	}
	return crc ^ 0xffffffffu;
}

static uint16_t rd16(const uint8_t *p)
{
	return ((uint16_t)p[0] << 8) | p[1];
}

static void wr16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)(v & 0xff);
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)(v & 0xff);
}

static void sysfs_write(const char *attr, const char *val)
{
	char path[128];
	FILE *fp;

	snprintf(path, sizeof(path), "%s/%s", GPON_SYSFS, attr);
	fp = fopen(path, "w");
	if (!fp) {
		fprintf(stderr, "f6600p-omcid: failed to open %s: %s\n", path, strerror(errno));
		return;
	}
	fputs(val, fp);
	fclose(fp);
}

static void load_serial_from_sysfs(void)
{
	char path[128], buf[32];
	FILE *fp;
	unsigned int b[4];

	snprintf(path, sizeof(path), "%s/serial", GPON_SYSFS);
	fp = fopen(path, "r");
	if (!fp)
		return;
	if (fgets(buf, sizeof(buf), fp) && strlen(buf) >= 12) {
		memcpy(g_serial, buf, 4);
		if (sscanf(buf + 4, "%02x%02x%02x%02x", &b[0], &b[1], &b[2], &b[3]) == 4) {
			g_serial[4] = b[0];
			g_serial[5] = b[1];
			g_serial[6] = b[2];
			g_serial[7] = b[3];
		}
	}
	fclose(fp);
}

static void program_tcont(uint16_t inst, uint16_t alloc_id)
{
	char cmd[32];
	unsigned int tcont_id = (inst & 0xff);

	if (tcont_id == 0 || tcont_id >= 32)
		tcont_id = 1;
	if (alloc_id == 0xffff || alloc_id == 0x00ff)
		return;
	snprintf(cmd, sizeof(cmd), "%u %u\n", alloc_id, tcont_id);
	sysfs_write("tcont", cmd);
	if (g_verbose)
		printf("OMCI: T-CONT inst=0x%04x -> Alloc-ID=%u mapped to T-CONT %u\n",
		       inst, alloc_id, tcont_id);
}

static void program_gem(uint16_t inst, uint16_t port_id, int add)
{
	char cmd[32];
	int i;

	if (add) {
		for (i = 0; i < g_gem_cnt; i++) {
			if (g_gems[i].inst == inst) {
				g_gems[i].port_id = port_id;
				break;
			}
		}
		if (i == g_gem_cnt && g_gem_cnt < 32) {
			g_gems[g_gem_cnt].inst = inst;
			g_gems[g_gem_cnt].port_id = port_id;
			g_gem_cnt++;
		}
		snprintf(cmd, sizeof(cmd), "%u add 0\n", port_id);
		sysfs_write("gem_port", cmd);
		if (g_verbose)
			printf("OMCI: GEM CTP inst=0x%04x -> GEM Port-ID=%u ADDED\n", inst, port_id);
	} else {
		for (i = 0; i < g_gem_cnt; i++) {
			if (g_gems[i].inst == inst) {
				snprintf(cmd, sizeof(cmd), "%u del\n", g_gems[i].port_id);
				sysfs_write("gem_port", cmd);
				if (g_verbose)
					printf("OMCI: GEM CTP inst=0x%04x -> GEM Port-ID=%u DELETED\n",
					       inst, g_gems[i].port_id);
				g_gems[i] = g_gems[--g_gem_cnt];
				break;
			}
		}
	}
}

/* Minimal static MIB upload entries (class, inst, mask, payload) */
struct mib_rec {
	uint16_t cls;
	uint16_t inst;
	uint16_t mask;
	uint8_t data[26];
};

static const struct mib_rec g_mib_sfu[] = {
	{ ME_ONU_G,        0x0000, 0x0000, { 0 } },
	{ ME_ONU2_G,       0x0000, 0x0000, { 0 } },
	{ ME_SW_IMAGE,     0x0000, 0x0000, { 0 } },
	{ ME_SW_IMAGE,     0x0001, 0x0000, { 0 } },
	{ ME_CARDHOLDER,   0x0101, 0x0000, { 0 } },
	{ ME_CIRCUIT_PACK, 0x0101, 0x0000, { 0 } },
	{ ME_PPTP_ETH_UNI, 0x0101, 0x0000, { 0 } },
	{ ME_PPTP_ETH_UNI, 0x0102, 0x0000, { 0 } },
	{ ME_PPTP_ETH_UNI, 0x0103, 0x0000, { 0 } },
	{ ME_PPTP_ETH_UNI, 0x0104, 0x0000, { 0 } },
	{ ME_ANI_G,        0x8001, 0x0000, { 0 } },
	{ ME_TCONT,        0x8001, 0x8000, { 0x00, 0xff } },
	{ ME_UNI_G,        0x0101, 0x0000, { 0 } },
	{ ME_UNI_G,        0x0102, 0x0000, { 0 } },
	{ ME_UNI_G,        0x0103, 0x0000, { 0 } },
	{ ME_UNI_G,        0x0104, 0x0000, { 0 } },
};

static const struct mib_rec g_mib_hgu[] = {
	{ ME_ONU_G,        0x0000, 0x0000, { 0 } },
	{ ME_ONU2_G,       0x0000, 0x0000, { 0 } },
	{ ME_SW_IMAGE,     0x0000, 0x0000, { 0 } },
	{ ME_SW_IMAGE,     0x0001, 0x0000, { 0 } },
	{ ME_CARDHOLDER,   0x0101, 0x0000, { 0 } },
	{ ME_CIRCUIT_PACK, 0x0101, 0x0000, { 0 } },
	{ ME_VEIP,         0x0101, 0x0000, { 0 } },
	{ ME_ANI_G,        0x8001, 0x0000, { 0 } },
	{ ME_TCONT,        0x8001, 0x8000, { 0x00, 0xff } },
	{ ME_UNI_G,        0x0101, 0x0000, { 0 } },
};

static const struct mib_rec *active_mib(size_t *cnt)
{
	if (g_hgu_mode) {
		*cnt = sizeof(g_mib_hgu) / sizeof(g_mib_hgu[0]);
		return g_mib_hgu;
	}
	*cnt = sizeof(g_mib_sfu) / sizeof(g_mib_sfu[0]);
	return g_mib_sfu;
}

static void copy_padded(uint8_t *dst, const char *src, size_t len)
{
	size_t n = strlen(src);
	if (n > len)
		n = len;
	memset(dst, 0, len);
	memcpy(dst, src, n);
}

static void handle_get(uint16_t cls, uint16_t inst, uint16_t mask, uint8_t *out)
{
	uint8_t *p = out + 11;

	out[8] = 0x00; /* Success */
	wr16(out + 9, mask);

	switch (cls) {
	case ME_ONU_DATA:
		if (mask & 0x8000)
			*p++ = g_mib_sync;
		break;
	case ME_CARDHOLDER:
	case ME_CIRCUIT_PACK:
		if (mask & 0x8000) { *p++ = g_hgu_mode ? 48 : 47; }               /* Actual unit type: 48=VEIP, 47=10/100/1000T */
		if (mask & 0x4000) { *p++ = g_hgu_mode ? 1 : 4; }                 /* Expected / Num ports */
		break;
	case ME_ONU_G:
		if (mask & 0x8000) { memcpy(p, g_serial, 4); p += 4; }            /* Vendor ID */
		if (mask & 0x4000) { copy_padded(p, g_hw_ver, 14); p += 14; }     /* Version */
		if (mask & 0x2000) { memcpy(p, g_serial, 8); p += 8; }            /* Serial Number */
		if (mask & 0x1000) { *p++ = 0; }                                  /* Traffic mgmt opt */
		if (mask & 0x0400) { *p++ = 0; }                                  /* Battery backup */
		if (mask & 0x0200) { *p++ = 0; }                                  /* Admin state */
		if (mask & 0x0100) { *p++ = 0; }                                  /* Oper state */
		break;
	case ME_ONU2_G:
		if (mask & 0x8000) { copy_padded(p, g_equip_id, 20); p += 20; }   /* Equipment ID */
		if (mask & 0x4000) { *p++ = 0x80; }                               /* OMCC version */
		if (mask & 0x2000) { wr16(p, 0x0001); p += 2; }                   /* Vendor prod code */
		if (mask & 0x1000) { *p++ = 1; }                                  /* Security cap */
		if (mask & 0x0800) { *p++ = 1; }                                  /* Security mode */
		if (mask & 0x0400) { wr16(p, 64); p += 2; }                       /* Total prio queues */
		if (mask & 0x0200) { *p++ = 8; }                                  /* Total schedulers */
		if (mask & 0x0100) { *p++ = 1; }                                  /* Mode */
		if (mask & 0x0080) { wr16(p, 256); p += 2; }                      /* Total GEM ports */
		break;
	case ME_SW_IMAGE:
		if (mask & 0x8000) {
			copy_padded(p, (inst == 0) ? g_sw_ver0 : g_sw_ver1, 14);
			p += 14;
		}
		if (mask & 0x4000) { *p++ = (inst == 0) ? 1 : 0; }                /* Is committed */
		if (mask & 0x2000) { *p++ = (inst == 0) ? 1 : 0; }                /* Is active */
		if (mask & 0x1000) { *p++ = 1; }                                  /* Is valid */
		break;
	case ME_TCONT:
		if (mask & 0x8000) { wr16(p, 0x00ff); p += 2; }
		break;
	case ME_VEIP:
		if (mask & 0x8000) { *p++ = 0; }                                  /* Admin state: unlock */
		if (mask & 0x4000) { *p++ = 0; }                                  /* Oper state: enabled */
		if (mask & 0x2000) { memset(p, 0, 25); p += 25; }                 /* Interdomain name */
		if (mask & 0x1000) { wr16(p, 0xffff); p += 2; }                   /* TCP/UDP ptr */
		if (mask & 0x0800) { wr16(p, 0xffff); p += 2; }                   /* IANA port */
		break;
	default:
		/* Zero-filled success response for any other ME */
		break;
	}
}

static void handle_omci(int fd, const uint8_t *rx, ssize_t rxlen)
{
	uint8_t tx[OMCI_FRAME_LEN];
	uint16_t tcid, cls, inst, mask;
	uint8_t mt, action;
	uint32_t crc;

	if (rxlen < 40)
		return;

	tcid = rd16(rx);
	mt = rx[2];
	action = mt & 0x1f;
	cls = rd16(rx + 4);
	inst = rd16(rx + 6);

	if (g_verbose) {
		uint32_t rx_crc = (rxlen >= 48) ? ((uint32_t)rx[44] << 24 | (uint32_t)rx[45] << 16 |
						   (uint32_t)rx[46] << 8 | rx[47]) : 0;
		printf("OMCI RX: tcid=0x%04x act=%u cls=%u inst=0x%04x len=%zd rx_crc=%08x calc=%08x\n",
		       tcid, action, cls, inst, rxlen, rx_crc, omci_crc32(rx, 44));
	}

	/* Only reply if AR (Ack Request, bit 6) is set */
	if (!(mt & 0x40))
		return;

	memset(tx, 0, sizeof(tx));
	wr16(tx + 0, tcid);
	tx[2] = (uint8_t)(0x20 | action); /* AK=1, AR=0 */
	tx[3] = rx[3];                    /* Device ID (0x0a) */
	wr16(tx + 4, cls);
	wr16(tx + 6, inst);

	switch (action) {
	case OMCI_MIB_RESET:
		g_mib_sync = 0;
		g_gem_cnt = 0;
		tx[8] = 0x00;
		break;

	case OMCI_MIB_UPLOAD: {
		size_t mib_cnt = 0;
		active_mib(&mib_cnt);
		wr16(tx + 8, (uint16_t)mib_cnt);
		break;
	}

	case OMCI_MIB_UPLOAD_NEXT: {
		uint16_t seq = rd16(rx + 8);
		size_t mib_cnt = 0;
		const struct mib_rec *mib = active_mib(&mib_cnt);
		if (seq < mib_cnt) {
			wr16(tx + 8, mib[seq].cls);
			wr16(tx + 10, mib[seq].inst);
			wr16(tx + 12, mib[seq].mask);
			memcpy(tx + 14, mib[seq].data, sizeof(mib[seq].data));
		}
		break;
	}

	case OMCI_GET:
		mask = rd16(rx + 8);
		handle_get(cls, inst, mask, tx);
		break;

	case OMCI_CREATE:
		g_mib_sync++;
		tx[8] = 0x00;
		if (cls == ME_GEM_PORT_CTP) {
			uint16_t port_id = rd16(rx + 8);
			program_gem(inst, port_id, 1);
		} else if (cls == ME_GEM_IWTP && g_gem_cnt == 0) {
			/* Some OLTs (e.g. ZTE F7607P) create ME 266 directly
			 * without a prior ME 268 Create; attr 1 (rx+8) is the
			 * GEM Port Network CTP ptr / GEM Port-ID.
			 */
			uint16_t port_id = rd16(rx + 8);
			if (port_id == 0 || port_id >= 4096)
				port_id = inst;
			if (port_id > 0 && port_id < 4096)
				program_gem(inst, port_id, 1);
		}
		break;

	case OMCI_SET:
		g_mib_sync++;
		mask = rd16(rx + 8);
		tx[8] = 0x00;
		if (cls == ME_ONU_DATA && (mask & 0x8000)) {
			g_mib_sync = rx[10];
		} else if (cls == ME_TCONT && (mask & 0x8000)) {
			uint16_t alloc_id = rd16(rx + 10);
			program_tcont(inst, alloc_id);
		} else if (cls == ME_GEM_PORT_CTP && (mask & 0x8000)) {
			uint16_t port_id = rd16(rx + 10);
			program_gem(inst, port_id, 1);
		}
		break;

	case OMCI_DELETE:
		g_mib_sync++;
		tx[8] = 0x00;
		if (cls == ME_GEM_PORT_CTP)
			program_gem(inst, 0, 0);
		break;

	case OMCI_REBOOT:
		tx[8] = 0x00;
		break;

	case OMCI_GET_NEXT:
	default:
		tx[8] = 0x00;
		break;
	}

	/* Baseline OMCI trailer: length = 0x0028 (40 bytes) + CRC32 */
	tx[40] = 0x00;
	tx[41] = 0x00;
	tx[42] = 0x00;
	tx[43] = 0x28;
	crc = omci_crc32(tx, 44);
	wr32(tx + 44, crc);

	if (send(fd, tx, g_tx_len, 0) < 0)
		fprintf(stderr, "f6600p-omcid: send failed: %s\n", strerror(errno));

	if (action == OMCI_REBOOT && g_allow_reboot) {
		if (g_verbose)
			printf("OMCI: OLT requested reboot (cls=%u inst=0x%04x) -> rebooting...\n", cls, inst);
		fflush(stdout);
		if (fork() == 0) {
			sleep(1);
			execl("/sbin/reboot", "reboot", (char *)NULL);
			_exit(0);
		}
	}
}

int main(int argc, char **argv)
{
	struct sockaddr_ll sll;
	uint8_t buf[2048];
	int fd, ifidx, i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-q"))
			g_verbose = 0;
		else if (!strcmp(argv[i], "-44"))
			g_tx_len = 44;
		else if (!strcmp(argv[i], "-L"))
			g_led_ctrl = 1;
		else if (!strcmp(argv[i], "-R"))
			g_allow_reboot = 1;
		else if (!strcmp(argv[i], "-m") && i + 1 < argc) {
			i++;
			g_hgu_mode = (!strcmp(argv[i], "hgu") || !strcmp(argv[i], "veip"));
		} else if (!strcmp(argv[i], "-V") && i + 1 < argc) {
			snprintf(g_hw_ver, sizeof(g_hw_ver), "%s", argv[++i]);
		} else if (!strcmp(argv[i], "-E") && i + 1 < argc) {
			snprintf(g_equip_id, sizeof(g_equip_id), "%s", argv[++i]);
		} else if (!strcmp(argv[i], "-0") && i + 1 < argc) {
			snprintf(g_sw_ver0, sizeof(g_sw_ver0), "%s", argv[++i]);
		} else if (!strcmp(argv[i], "-1") && i + 1 < argc) {
			snprintf(g_sw_ver1, sizeof(g_sw_ver1), "%s", argv[++i]);
		}
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGCHLD, SIG_IGN);

	load_serial_from_sysfs();

	ifidx = if_nametoindex(OMCI_DEV);
	if (ifidx == 0) {
		fprintf(stderr, "f6600p-omcid: interface '%s' not found\n", OMCI_DEV);
		return 1;
	}

	fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
	if (fd < 0) {
		perror("socket(AF_PACKET)");
		return 1;
	}

	memset(&sll, 0, sizeof(sll));
	sll.sll_family = AF_PACKET;
	sll.sll_protocol = htons(ETH_P_ALL);
	sll.sll_ifindex = ifidx;
	if (bind(fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
		perror("bind(omci)");
		close(fd);
		return 1;
	}

	printf("f6600p-omcid: listening on %s (ifindex=%d)\n", OMCI_DEV, ifidx);
	fflush(stdout);

	update_leds_from_state();

	while (g_running) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		int pr = poll(&pfd, 1, 1000);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			perror("poll");
			break;
		}
		if (pr > 0 && (pfd.revents & POLLIN)) {
			ssize_t n = recv(fd, buf, sizeof(buf), 0);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				perror("recv");
				break;
			}
			handle_omci(fd, buf, n);
			fflush(stdout);
		}
		update_leds_from_state();
	}

	close(fd);
	return 0;
}
