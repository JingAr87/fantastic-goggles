// SPDX-License-Identifier: GPL-2.0-only
/*
 * f6600p-bob: Opt-in Semtech GN25L95 BOSA-on-Board loader & SFF-8472 DDM reader
 * for ZTE ZXHN F6600P (ZX279128S) over /dev/i2c-0.
 *
 * Safety default: always forces SFF-8472 Soft TX Disable (A2h:0x6E bit 6) ON
 * during calibration load so the GPON TX laser remains OFF until explicitly enabled.
 */

#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BOB_DEV_DEFAULT		"/dev/i2c-0"
#define BOB_BIN_DEFAULT		"/tagparam/bob_GN25L95_gpon.bin"
#define BOB_BIN_SIZE		1028
#define BOB_DATA_SIZE		1024

#define ADDR_A0			0x50
#define ADDR_A2			0x51

#define REG_A2_STATUS_CTRL	0x6e
#define REG_A2_TABLE_SEL	0x7f
#define REG_A2_TAB2_C4		0xc4

static uint32_t calc_crc32(const uint8_t *buf, size_t len)
{
	uint32_t crc = 0xffffffffu;
	size_t i;

	for (i = 0; i < len; i++) {
		int bit;

		crc ^= buf[i];
		for (bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1u));
	}
	return ~crc;
}

static int i2c_read_regs(int fd, uint8_t addr, uint8_t reg, uint8_t *out, size_t len)
{
	size_t off = 0;

	while (off < len) {
		uint8_t chunk = (len - off > 16) ? 16 : (uint8_t)(len - off);
		uint8_t r = (uint8_t)(reg + off);
		struct i2c_msg msgs[2] = {
			{ .addr = addr, .flags = 0,        .len = 1,     .buf = &r },
			{ .addr = addr, .flags = I2C_M_RD, .len = chunk, .buf = out + off },
		};
		struct i2c_rdwr_ioctl_data rdwr = { .msgs = msgs, .nmsgs = 2 };

		if (ioctl(fd, I2C_RDWR, &rdwr) < 0)
			return -errno;
		off += chunk;
	}
	return 0;
}

static int i2c_write_byte(int fd, uint8_t addr, uint8_t reg, uint8_t val)
{
	uint8_t buf[2] = { reg, val };
	struct i2c_msg msg = { .addr = addr, .flags = 0, .len = 2, .buf = buf };
	struct i2c_rdwr_ioctl_data rdwr = { .msgs = &msg, .nmsgs = 1 };

	if (ioctl(fd, I2C_RDWR, &rdwr) < 0)
		return -errno;
	return 0;
}

static bool a2_lower_writable(uint8_t reg)
{
	/* 0x00..0x5F thresholds/cal, 0x6A..0x7A control/flags (skip 0x60..0x69 live DDM, 0x7B..0x7F pwd/sel) */
	if (reg <= 0x5f)
		return true;
	if (reg >= 0x6a && reg <= 0x7a)
		return true;
	return false;
}

static bool a2_tab0_writable(uint8_t off)
{
	/* Writable 0x80..0xF9 and 0xFC..0xFD (skip 0xFA..0xFB and 0xFE..0xFF) */
	if (off == 0x7a || off == 0x7b || off == 0x7e || off == 0x7f)
		return false;
	return true;
}

static bool a2_tab2_writable(uint8_t off)
{
	/* Writable 0xA0..0xE7 (off 0x20..0x67), skipping 0xC6, 0xC8, 0xD1 */
	if (off < 0x20 || off > 0x67)
		return false;
	if (off == 0x46 || off == 0x48 || off == 0x51)
		return false;
	return true;
}

static int write_region(int fd, uint8_t addr, uint8_t start_reg,
			const uint8_t *data, size_t len,
			bool (*is_writable)(uint8_t))
{
	size_t i;

	for (i = 0; i < len; i++) {
		if (is_writable && !is_writable((uint8_t)i))
			continue;
		if (i2c_write_byte(fd, addr, (uint8_t)(start_reg + i), data[i]) < 0)
			return -1;
		usleep(1000);
	}
	return 0;
}

static int load_a2_table(int fd, uint8_t table, const uint8_t *data,
			 bool (*is_writable)(uint8_t))
{
	if (i2c_write_byte(fd, ADDR_A2, REG_A2_TABLE_SEL, table) < 0)
		return -1;
	usleep(5000);
	return write_region(fd, ADDR_A2, 0x80, data, 128, is_writable);
}

static int cmd_probe(int fd)
{
	uint8_t a0[64];
	char vendor[17], part[17], rev[5];
	int ret;

	ret = i2c_read_regs(fd, ADDR_A0, 0x00, a0, sizeof(a0));
	if (ret < 0) {
		fprintf(stderr, "probe failed on 0x50: %s\n", strerror(-ret));
		return 1;
	}

	memcpy(vendor, a0 + 0x14, 16);
	vendor[16] = '\0';
	memcpy(part, a0 + 0x28, 16);
	part[16] = '\0';
	memcpy(rev, a0 + 0x38, 4);
	rev[4] = '\0';

	printf("id=0x%02x ext=0x%02x conn=0x%02x vendor=\"%s\" part=\"%s\" rev=\"%s\"\n",
	       a0[0], a0[1], a0[2], vendor, part, rev);
	return 0;
}

static int cmd_ddm(int fd, bool as_json)
{
	uint8_t ddm[16], a0[64];
	char vendor[17], part[17];
	int16_t raw_temp;
	uint16_t raw_vcc, raw_bias, raw_tx, raw_rx;
	double temp_c, vcc_v, bias_ma, tx_mw, rx_mw, tx_dbm, rx_dbm;
	uint8_t sc;
	int ret;

	memset(vendor, 0, sizeof(vendor));
	memset(part, 0, sizeof(part));
	if (i2c_read_regs(fd, ADDR_A0, 0x00, a0, sizeof(a0)) == 0) {
		memcpy(vendor, a0 + 0x14, 16);
		memcpy(part, a0 + 0x28, 16);
		for (int i = 15; i >= 0 && vendor[i] == ' '; i--) vendor[i] = '\0';
		for (int i = 15; i >= 0 && part[i] == ' '; i--) part[i] = '\0';
	}

	ret = i2c_read_regs(fd, ADDR_A2, 0x60, ddm, sizeof(ddm));
	if (ret < 0) {
		fprintf(stderr, "DDM read failed on 0x51: %s\n", strerror(-ret));
		return 1;
	}

	raw_temp = (int16_t)((ddm[0] << 8) | ddm[1]);
	raw_vcc  = (uint16_t)((ddm[2] << 8) | ddm[3]);
	raw_bias = (uint16_t)((ddm[4] << 8) | ddm[5]);
	raw_tx   = (uint16_t)((ddm[6] << 8) | ddm[7]);
	raw_rx   = (uint16_t)((ddm[8] << 8) | ddm[9]);
	sc       = ddm[0x0e];

	temp_c  = raw_temp / 256.0;
	vcc_v   = raw_vcc * 0.0001;
	bias_ma = raw_bias * 0.002;
	tx_mw   = raw_tx * 0.0001;
	rx_mw   = raw_rx * 0.0001;
	tx_dbm  = (tx_mw > 1e-6) ? (10.0 * log10(tx_mw)) : -40.0;
	rx_dbm  = (rx_mw > 1e-6) ? (10.0 * log10(rx_mw)) : -40.0;

	if (as_json) {
		printf("{\"vendor\":\"%s\",\"part\":\"%s\","
		       "\"temp_c\":%.2f,\"vcc_v\":%.3f,\"bias_ma\":%.2f,"
		       "\"tx_dbm\":%.2f,\"rx_dbm\":%.2f,"
		       "\"tx_disable\":%d,\"tx_fault\":%d,\"rx_sd\":%d,\"los\":%d,\"status_reg\":\"0x%02x\"}\n",
		       vendor, part, temp_c, vcc_v, bias_ma, tx_dbm, rx_dbm,
		       !!(sc & 0xc0), !!(sc & 0x04), !!(sc & 0x02), !(sc & 0x02), sc);
	} else {
		printf("BoB: %s %s\n", vendor, part);
		printf("  Temp      : %.2f C\n", temp_c);
		printf("  VCC       : %.3f V\n", vcc_v);
		printf("  TX Bias   : %.2f mA\n", bias_ma);
		printf("  TX Power  : %.2f dBm (raw=%u)\n", tx_dbm, raw_tx);
		printf("  RX Power  : %.2f dBm (raw=%u)\n", rx_dbm, raw_rx);
		printf("  Flags     : status=0x%02x (TX_DIS=%d TX_FAULT=%d RX_SD=%d LOS=%d)\n",
		       sc, !!(sc & 0xc0), !!(sc & 0x04), !!(sc & 0x02), !(sc & 0x02));
	}
	return 0;
}

static int cmd_dump(int fd)
{
	uint8_t buf[128];
	int i;

	if (i2c_read_regs(fd, ADDR_A2, 0x60, buf, 32) == 0) {
		printf("A2 0x60..0x7f:");
		for (i = 0; i < 32; i++)
			printf("%s%02x", (i % 16 == 0) ? "\n  " : " ", buf[i]);
		printf("\n");
	}
	i2c_write_byte(fd, ADDR_A2, REG_A2_TABLE_SEL, 2);
	usleep(5000);
	if (i2c_read_regs(fd, ADDR_A2, 0xa0, buf, 48) == 0) {
		printf("A2 Table2 0xa0..0xcf:");
		for (i = 0; i < 48; i++)
			printf("%s%02x", (i % 16 == 0) ? "\n  " : " ", buf[i]);
		printf("\n");
	}
	return 0;
}

static int cmd_tx_disable(int fd, int disable)
{
	uint8_t sc = 0;

	if (i2c_read_regs(fd, ADDR_A2, REG_A2_STATUS_CTRL, &sc, 1) < 0) {
		fprintf(stderr, "failed to read A2:0x6e\n");
		return 1;
	}
	if (disable)
		sc |= 0x40;
	else
		sc &= (uint8_t)~0x40;

	if (i2c_write_byte(fd, ADDR_A2, REG_A2_STATUS_CTRL, sc) < 0) {
		fprintf(stderr, "failed to write A2:0x6e\n");
		return 1;
	}
	if (!disable) {
		/* Matches stock init_GN25L95 tail: after TX_DIS=0, select Table 2 and write 0x6a to 0xA0 */
		usleep(5000);
		i2c_write_byte(fd, ADDR_A2, REG_A2_TABLE_SEL, 2);
		usleep(5000);
		i2c_write_byte(fd, ADDR_A2, 0xa0, 0x6a);
	}
	printf("TX soft-disable set to %d (A2:0x6e=0x%02x)\n", !!disable, sc);
	return 0;
}

static int cmd_load(int fd, const char *path)
{
	uint8_t buf[BOB_BIN_SIZE];
	uint32_t expected_crc, actual_crc;
	uint8_t saved_c4 = 0;
	FILE *fp;

	fp = fopen(path, "rb");
	if (!fp) {
		fprintf(stderr, "cannot open %s: %s\n", path, strerror(errno));
		return 1;
	}
	if (fread(buf, 1, sizeof(buf), fp) != sizeof(buf)) {
		fprintf(stderr, "short read on %s (expected %d bytes)\n", path, BOB_BIN_SIZE);
		fclose(fp);
		return 1;
	}
	fclose(fp);

	expected_crc = (uint32_t)buf[1024] | ((uint32_t)buf[1025] << 8) |
		       ((uint32_t)buf[1026] << 16) | ((uint32_t)buf[1027] << 24);
	actual_crc = calc_crc32(buf, BOB_DATA_SIZE);
	if (actual_crc != expected_crc) {
		fprintf(stderr, "CRC32 mismatch on %s: got 0x%08x expected 0x%08x\n",
			path, actual_crc, expected_crc);
		return 1;
	}

	/* Safety: force Soft TX Disable bit 6 ON inside A2_LOWER image */
	buf[0x100 + REG_A2_STATUS_CTRL] |= 0x40;

	/* Follow stock GN25L95.ko load order: A0 -> T4 -> T5 -> T6 -> A2_LOWER -> T2 -> T0 */
	if (write_region(fd, ADDR_A0, 0x00, buf + 0x000, 256, NULL) < 0) {
		fprintf(stderr, "failed loading A0\n");
		return 1;
	}
	if (load_a2_table(fd, 4, buf + 0x280, NULL) < 0 ||
	    load_a2_table(fd, 5, buf + 0x300, NULL) < 0 ||
	    load_a2_table(fd, 6, buf + 0x380, NULL) < 0) {
		fprintf(stderr, "failed loading A2 tables 4/5/6\n");
		return 1;
	}

	/* Temporarily clear A2:Table2:0xC4 while writing A2_LOWER */
	i2c_write_byte(fd, ADDR_A2, REG_A2_TABLE_SEL, 2);
	usleep(5000);
	i2c_read_regs(fd, ADDR_A2, REG_A2_TAB2_C4, &saved_c4, 1);
	usleep(5000);
	i2c_write_byte(fd, ADDR_A2, REG_A2_TAB2_C4, 0);
	if (write_region(fd, ADDR_A2, 0x00, buf + 0x100, 128, a2_lower_writable) < 0) {
		i2c_write_byte(fd, ADDR_A2, REG_A2_TAB2_C4, saved_c4);
		fprintf(stderr, "failed loading A2_LOWER\n");
		return 1;
	}
	i2c_write_byte(fd, ADDR_A2, REG_A2_TAB2_C4, saved_c4);

	if (load_a2_table(fd, 2, buf + 0x200, a2_tab2_writable) < 0 ||
	    load_a2_table(fd, 0, buf + 0x180, a2_tab0_writable) < 0) {
		fprintf(stderr, "failed loading A2 tables 2/0\n");
		return 1;
	}

	/* Leave Table 2 selected and write 0x6a to Table 2:0xA0 (matches stock init_GN25L95) */
	i2c_write_byte(fd, ADDR_A2, REG_A2_TABLE_SEL, 2);
	usleep(5000);
	i2c_write_byte(fd, ADDR_A2, 0xa0, 0x6a);

	/* Enforce TX laser OFF until explicitly enabled */
	cmd_tx_disable(fd, 1);

	printf("Loaded %s (CRC32=0x%08x, Table2:0xA0=0x6a, TX laser forced OFF)\n", path, actual_crc);
	return 0;
}

int main(int argc, char **argv)
{
	const char *dev = BOB_DEV_DEFAULT;
	int fd, rc;

	if (argc < 2) {
		fprintf(stderr,
			"Usage: %s [-d /dev/i2c-0] <probe | ddm [--json] | load [cal.bin] | tx-disable <1|0>>\n",
			argv[0]);
		return 2;
	}

	int argi = 1;
	if (argc >= 4 && strcmp(argv[1], "-d") == 0) {
		dev = argv[2];
		argi = 3;
	}

	fd = open(dev, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "open(%s): %s\n", dev, strerror(errno));
		return 1;
	}

	if (strcmp(argv[argi], "probe") == 0) {
		rc = cmd_probe(fd);
	} else if (strcmp(argv[argi], "ddm") == 0) {
		bool j = (argi + 1 < argc && strcmp(argv[argi + 1], "--json") == 0);
		rc = cmd_ddm(fd, j);
	} else if (strcmp(argv[argi], "load") == 0) {
		const char *bin = (argi + 1 < argc) ? argv[argi + 1] : BOB_BIN_DEFAULT;
		rc = cmd_load(fd, bin);
	} else if (strcmp(argv[argi], "dump") == 0) {
		rc = cmd_dump(fd);
	} else if (strcmp(argv[argi], "tx-disable") == 0 && argi + 1 < argc) {
		rc = cmd_tx_disable(fd, atoi(argv[argi + 1]) ? 1 : 0);
	} else {
		fprintf(stderr, "Unknown command: %s\n", argv[argi]);
		rc = 2;
	}

	close(fd);
	return rc;
}
