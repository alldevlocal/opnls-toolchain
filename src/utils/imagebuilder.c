/*
 * Build a complete OpnLS flash image in the layout the first-stage
 * bootloader uses (see uart_bootloader/layout.h):
 *
 *   0x0000 - 0x4fff  first-stage bootloader (RTL837x)
 *   0x0000 - 0x3fff  RTL836x only: 00 40 then the code-RAM part from 0x2
 *   0x5000 - 0xbffd  fw_updater
 *   0xbffe - 0xbfff  CRC16 of the fw_updater
 *   0xc000 - config   application main-code region:
 *                     0xc000  2 bytes  N = region size / 256
 *                     0xc002  ...      code for code RAM 0x0000-0x3ffd
 *                     0x10000 - ...    banked code (banks 2..5), web UI data
 *                     0xbffc+N*256  2 bytes  M = configuration start / 256
 *                     0xbffe+N*256  2 bytes  CRC16 of the region
 *   ... - flash end  configuration
 *
 * The region ends where the configuration starts, so its CRC covers the code
 * RAM part, the banked code and the web UI data alike.  M and the CRC are
 * written here, but the CRC itself is only correct once the web UI and the
 * configuration are in the image, so toolchain/bin/utils/crc_calculator fills it in
 * after them.
 *
 * Without -b the image is for the RTL836x, which has no first stage.  Its
 * reset autoload reads flash 0x0 like the RTL837x one, so the same 00 40
 * header and the app's code-RAM part sit at 0x0-0x3fff there.  The replica
 * at 0xc002-0xffff keeps the N*256-byte region at 0xc000 complete: an
 * fw_updater that writes from 0xc000 updates it without knowing about 0x2.
 *
 * PSBANK n maps flash 0x4000 + (n - 1) * 0xc000 to the CPU window
 * 0x4000-0xffff, so a bank linked by SDCC at logical bank n belongs at that
 * flash address.  BANK1 therefore cannot be used for application code: PSBANK
 * 1 is the bootloader's own window (0x4000-0xffff), which holds the first
 * stage and the fw_updater.  The application links its former BANK1 code at
 * 0x54000 (bank 5, flash 0x34000) instead.
 */
#include <stdint.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <argp.h>
#include <stdbool.h>


/* Flash layout, mirrored from uart_bootloader/layout.h. */
#define IMAGE_SIZE	0x80000UL	/* 512 KiB: what the build produces */
#define FLASH_MAX_SIZE	0x400000UL	/* 4 MiB, the largest supported part */
#define FIRST_STAGE_END	0x5000UL	/* the bootloader image ends here */
#define FW_UPDATER_START	0x5000UL
#define FW_UPDATER_END	0xbffeUL	/* the fw_updater image spans 0x5000-0xbfff */
#define APP_START	0xc000UL
/* The main-code region runs from APP_START to the configuration start, so it
 * covers the code RAM part, the banked code and the web UI data: with the
 * configuration at 0x78000 that is 0x6c000 bytes, N = 0x6c0 (1728).  The
 * header at APP_START names it in 256-byte chunks. */
#define APP_REGION_MIN	0x4000UL	/* the 16 KiB code RAM window */
#define APP_CODE_LEN	(APP_REGION_MIN - 2)	/* flash 0xc002-0xffff */
/* PSBANK n maps flash 0x4000 + (n - 1) * 0xc000, 0xc000 bytes long. */
#define BANK_FLASH(bank)	(0x4000UL + (uint32_t)((bank) - 1) * 0xc000UL)
#define BANK_LEN	0xc000UL
#define BANK_MAX	0x1f		/* PSBANK is five bits wide */
#define CRC_RESIDUE	0xb001

/* Use a 4MB buffer, the maximum flash rom size */
uint8_t buffer[FLASH_MAX_SIZE];

const char *argp_program_version = "imagebuilder 0.2";
const char *argp_program_bug_address = "https://github.com/logicog/OpnLS/issues";
static char doc[] =
	"Create a flash image in the first-stage bootloader's layout: bootloader "
	"at 0, fw_updater at 0x5000 and the application from 0xc000.  Without "
	"-b the image is for the RTL836x, which has no first stage: the "
	"application's code-RAM part sits at 0x2 and is repeated at 0xc002.";
static char args_doc[] = "OUTPUT_IMAGE";
static struct argp_option options[] = {
	{ "input", 'i', "FILE", 0, "Linked application image (opnls.img)"},
	{ "bootloader", 'b', "FILE", 0, "First-stage bootloader image (RTL837x; omit for RTL836x)"},
	{ "fw_updater", 'm', "FILE", 0, "fw_updater image (0x5000-0xbfff)"},
	{ "config", 'c', "ADDR", 0, "Configuration start in flash (for M)"},
	{ "html", 'H', "ADDR", 0, "Web UI data start in flash (reserved area)"},
	{ "size", 's', "SIZE", 0, "Image size, default 0x80000"},
	{ 0 }
};


struct arguments {
	char *input_file;
	char *bootloader_file;
	char *fw_updater_file;
	uint32_t config_start;
	uint32_t html_start;
	uint32_t image_size;
};


static error_t parse_opt(int key, char *arg, struct argp_state *state)
{
	struct arguments *arguments = state->input;
	char *end;

	switch (key) {
	case 'i':
		arguments->input_file = arg;
		break;
	case 'b':
		arguments->bootloader_file = arg;
		break;
	case 'm':
		arguments->fw_updater_file = arg;
		break;
	case 'c':
	case 'H':
	case 's':
		errno = 0;
		unsigned long value = strtoul(arg, &end, 0);
		if (errno || *end || end == arg) {
			argp_error(state, "invalid number: %s", arg);
			return ARGP_ERR_UNKNOWN;
		}
		if (key == 'c')
			arguments->config_start = value;
		else if (key == 'H')
			arguments->html_start = value;
		else
			arguments->image_size = value;
		break;
	case ARGP_KEY_END:
		if (state->arg_num < 1)  // Expect 1 command line argument at end
			argp_usage(state);
		break;
	default:
		return ARGP_ERR_UNKNOWN;
	}
	return 0;
}


static struct argp argp = {
	options, parse_opt, args_doc, doc, 0, 0, 0
};


static uint16_t crc16_update(uint16_t crc, uint8_t byte)
{
	crc ^= byte;
	for (int i = 0; i < 8; i++)
		crc = crc & 1 ? (crc >> 1) ^ 0xA001 : crc >> 1;

	return crc;
}


/*
 * Read a file into buffer at the given flash address.  The data must fit
 * between addr and limit.
 */
static bool read_into(const char *name, uint32_t addr, uint32_t limit,
		      size_t *length)
{
	FILE *inptr = fopen(name, "rb");
	if (inptr == NULL) {
		printf("Cannot open %s: %s\n", name, strerror(errno));
		return false;
	}

	size_t size = 0;
	if (fseek(inptr, 0L, SEEK_END) == 0)
		size = (size_t)ftell(inptr);
	rewind(inptr);

	if (size > limit - addr) {
		printf("%s: %zu bytes do not fit at 0x%x (ends at 0x%x)\n",
		       name, size, addr, limit);
		fclose(inptr);
		return false;
	}

	size_t bytes_read = fread(buffer + addr, 1, size, inptr);
	fclose(inptr);
	if (bytes_read != size) {
		printf("Error reading %s\n", name);
		return false;
	}
	if (length)
		*length = size;

	return true;
}


/* True when every byte of the bank is zero, i.e. the linker put no code there. */
static bool bank_is_empty(const uint8_t *app, size_t app_size, uint32_t src)
{
	if (src >= app_size)
		return true;
	size_t end = src + BANK_LEN;
	if (end > app_size)
		end = app_size;
	for (size_t i = src; i < end; i++)
		if (app[i])
			return false;

	return true;
}


int main(int argc, char **argv)
{
	struct arguments arguments;
	int arg_index;
	uint32_t app_region_len;
	uint32_t app_chunks;
	uint32_t app_m_addr;
	uint32_t app_crc_addr;

	arguments.input_file = NULL;
	arguments.bootloader_file = NULL;
	arguments.fw_updater_file = NULL;
	arguments.config_start = 0;
	arguments.html_start = 0;
	arguments.image_size = IMAGE_SIZE;

	argp_parse(&argp, argc, argv, 0, &arg_index, &arguments);

	/* -b is optional: without it the image is the RTL836x layout, which
	 * has no first stage. */
	if (!arguments.input_file || !arguments.fw_updater_file) {
		printf("The application (-i) and the fw_updater (-m) images are "
		       "required.  Add -b for an RTL837x image with a first-stage "
		       "bootloader.\n");
		return 5;
	}
	/* The main-code region ends where the configuration starts, in whole
	 * 256-byte chunks, and has to hold at least the code RAM window. */
	if (arguments.config_start < APP_START + APP_REGION_MIN ||
	    (arguments.config_start - APP_START) % 256) {
		printf("Configuration start 0x%x does not leave a 256-byte aligned "
		       "application region of at least 0x%x bytes above 0x%x\n",
		       arguments.config_start, (unsigned)APP_REGION_MIN,
		       (unsigned)APP_START);
		return 5;
	}
	app_region_len = arguments.config_start - APP_START;
	app_chunks = app_region_len / 256;
	app_m_addr = APP_START + app_region_len - 4;
	app_crc_addr = APP_START + app_region_len - 2;

	if (arguments.image_size > FLASH_MAX_SIZE ||
	    arguments.image_size < arguments.config_start) {
		printf("Image size 0x%x is outside 0x%x-0x%x\n",
		       arguments.image_size, arguments.config_start,
		       (unsigned)FLASH_MAX_SIZE);
		return 5;
	}

	/* Unwritten areas stay erased, like the flash they end up in. */
	memset(buffer, 0xff, FLASH_MAX_SIZE);

	/* The bootloader, with its prefetch header at flash 0.  Without one,
	 * the prefetch header is written below, before the application code. */
	size_t boot_len = 0;
	if (arguments.bootloader_file) {
		if (!read_into(arguments.bootloader_file, 0, FIRST_STAGE_END,
			      &boot_len))
			return 5;
		if (boot_len < 3 || buffer[0] != 0x00 || buffer[1] != 0x40 ||
		    buffer[2] != 0x02) {
			printf("%s: does not start with the 00 40 prefetch header "
			       "and a LJMP; not a first-stage bootloader image\n",
			       arguments.bootloader_file);
			return 5;
		}
	}

	/* The fw_updater, CRC included. */
	size_t fw_updater_len = 0;
	if (!read_into(arguments.fw_updater_file, FW_UPDATER_START, FW_UPDATER_END + 2, &fw_updater_len))
		return 5;
	if (fw_updater_len != FW_UPDATER_END + 2 - FW_UPDATER_START) {
		printf("%s: is %zu bytes, the fw_updater region needs %u\n",
		       arguments.fw_updater_file, fw_updater_len,
		       (unsigned)(FW_UPDATER_END + 2 - FW_UPDATER_START));
		return 5;
	}
	uint16_t crc = 0;
	for (uint32_t i = FW_UPDATER_START; i < FW_UPDATER_END + 2; i++)
		crc = crc16_update(crc, buffer[i]);
	if (crc != CRC_RESIDUE) {
		printf("%s: CRC16 residue is 0x%04x, expected 0x%04x; the "
		       "bootloader would reject the fw_updater\n",
		       arguments.fw_updater_file, crc, CRC_RESIDUE);
		return 5;
	}

	/* The application, read whole so the banks can be placed from it. */
	static uint8_t app[FLASH_MAX_SIZE];
	FILE *inptr = fopen(arguments.input_file, "rb");
	if (inptr == NULL) {
		printf("Cannot open %s: %s\n", arguments.input_file,
		       strerror(errno));
		return 5;
	}
	size_t app_size = fread(app, 1, sizeof(app), inptr);
	if (!feof(inptr)) {
		printf("%s: larger than the %u-byte flash\n",
		       arguments.input_file, (unsigned)sizeof(app));
		fclose(inptr);
		return 5;
	}
	fclose(inptr);
	if (app_size < APP_REGION_MIN) {
		printf("%s: is %zu bytes, the code RAM window needs %u\n",
		       arguments.input_file, app_size,
		       (unsigned)APP_REGION_MIN);
		return 5;
	}

	/* Main code: flash 0xc002-0xffff runs from code RAM 0x0000-0x3ffd.
	 * Without a bootloader the reset autoload reads it from flash
	 * 0x0002-0x3fff, so the same bytes are written there too. */
	memcpy(buffer + APP_START + 2, app, APP_CODE_LEN);
	if (!arguments.bootloader_file) {
		buffer[0] = 0x00;
		buffer[1] = 0x40;
		memcpy(buffer + 2, app, APP_CODE_LEN);
	}

	/* Banked code, bank 2 upwards.  Bank 1 is the bootloader's window. */
	for (uint8_t bank = 1; bank <= BANK_MAX; bank++) {
		uint32_t src = (uint32_t)bank * 0x10000UL + 0x4000UL;
		if (bank_is_empty(app, app_size, src))
			continue;
		if (bank == 1) {
			printf("%s: code at logical 0x%x (BANK1): PSBANK 1 maps "
			       "flash 0x4000-0xffff, which holds the bootloader "
			       "and the fw_updater; link BANK1 above that, e.g. "
			       "-Wl-bBANK1=0x54000\n",
			       arguments.input_file, src);
			return 5;
		}
		uint32_t dest = BANK_FLASH(bank);
		if (dest + BANK_LEN > arguments.image_size) {
			printf("Bank %u maps to flash 0x%x, past the 0x%x-byte "
			       "image\n", bank, dest, arguments.image_size);
			return 5;
		}
		if (arguments.html_start && dest + BANK_LEN > arguments.html_start) {
			printf("Bank %u maps to flash 0x%x-0x%x, which overlaps "
			       "the web UI data at 0x%x\n", bank, dest,
			       dest + (unsigned)BANK_LEN - 1,
			       arguments.html_start);
			return 5;
		}
		size_t len = app_size > src ? app_size - src : 0;
		if (len > BANK_LEN)
			len = BANK_LEN;
		memcpy(buffer + dest, app + src, len);
		printf("Bank %u: %zu bytes at flash 0x%x\n", bank, len, dest);
	}

	/* Header and M of the main-code region.  The CRC covers the web UI data
	 * and the configuration as well, which are added after this tool, so its
	 * two bytes stay erased here and toolchain/bin/utils/crc_calculator fills them. */
	buffer[APP_START] = app_chunks & 0xff;
	buffer[APP_START + 1] = app_chunks >> 8;
	buffer[app_m_addr] = (arguments.config_start >> 8) & 0xff;
	buffer[app_m_addr + 1] = (arguments.config_start >> 16) & 0xff;
	buffer[app_crc_addr] = 0xff;
	buffer[app_crc_addr + 1] = 0xff;

	if (arguments.bootloader_file)
		printf("Bootloader: %zu bytes at 0x0\n", boot_len);
	else
		printf("No bootloader: RTL836x autoload layout at 0x0\n");
	printf("fw_updater: %zu bytes at 0x%lx\n", fw_updater_len,
	       (unsigned long)FW_UPDATER_START);
	printf("Application: N=%lu (0x%lx bytes), M=0x%x, CRC at 0x%lx\n",
	       (unsigned long)app_chunks, (unsigned long)app_region_len,
	       arguments.config_start >> 8, (unsigned long)app_crc_addr);

	int outptr = creat(argv[arg_index], S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP);
	if (!outptr) {
		printf("Cannot open %s: %s\n", argv[arg_index], strerror(errno));
		return 5;
	}
	size_t written = write(outptr, buffer, arguments.image_size);
	if (written != arguments.image_size) {
		printf("Error writing output file.\n");
		close(outptr);
		return 5;
	}
	close(outptr);
	printf("%s: 0x%x bytes\n", argv[arg_index], arguments.image_size);

	return 0;
}
